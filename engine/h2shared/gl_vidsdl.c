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
#define MAXWIDTH		10000
#define MAXHEIGHT		10000
#define MIN_WIDTH		320
/* 320x200: the minimum Quake and WinHexen2 define, and a smaller virtual
 * canvas would be an engine bug (Spoike).  The mode floor had been raised to
 * 240 without a recorded reason, so `-width 320 -height 200` was rejected as
 * "invalid" and silently ran at 640x480.  Checked at a real 320x200 before
 * lowering it: the HUD, console, in-game view and menus all render; the one
 * collision -- the main menu's renderer label printing over QUIT -- yields to
 * the menu now (M_Main_Draw).  One floor serves both the modes and the
 * console/HUD canvas again; MIN_HEIGHT was the second spelling of it.
 * uhexen2-c01c, GitHub #135. */
#define MIN_HEIGHT		200
#define MAX_DESC		33

typedef struct {
	modestate_t	type;
	int			width;
	int			height;
	int			modenum;
	int			fullscreen;
	int			bpp;
	int			halfscreen;
	char		modedesc[MAX_DESC];
} vmode_t;

typedef struct {
	int	width;
	int	height;
} stdmode_t;

#define RES_640X480	3
static const stdmode_t	std_modes[] = {
// NOTE: keep this list in order
	{320, 240},	// 0
	{400, 300},	// 1
	{512, 384},	// 2
	{640, 480},	// 3 == RES_640X480, this is our default, below
			//		this is the lowresmodes region.
			//		either do not change its order,
			//		or change the above define, too
	{800,  600},	// 4, RES_640X480 + 1
	{1024, 768},	// 5, RES_640X480 + 2
	{1280, 1024},	// 6
	{1600, 1200}	// 7
};

#define MAX_MODE_LIST	128
#define MAX_STDMODES	(sizeof(std_modes) / sizeof(std_modes[0]))
#define NUM_LOWRESMODES	(RES_640X480)
static vmode_t	fmodelist[MAX_MODE_LIST+1];	// list of enumerated fullscreen modes
static vmode_t	wmodelist[MAX_STDMODES +1];	// list of standart 4:3 windowed modes
static vmode_t	*modelist;	// modelist in use, points to one of the above lists

static int	num_fmodes;
static int	num_wmodes;
static int	*nummodes;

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
/* -gpu was given and VID_SetMode has not tried SDL_GPU yet. */
static qboolean		vid_gpu_try;
#ifdef GL_DLSYM
static qboolean GL_OpenLibrary (const char *name);	/* the GL fallback */
#endif
/* SDL_GPU has had its one attempt this process (VID_SetMode). */
static qboolean		vid_gpu_tried;
/* Why OpenGL could not start, once SDL_GPU has been asked to stand in (#833). */
static char		vid_gl_refused[256];
#endif
static int	vid_menu_fs;	/* 0=windowed, 1=borderless, 2=fullscreen */

// vars for vid state
viddef_t	vid;			// global video state
modestate_t	modestate = MS_UNINIT;
static int	vid_default = -1;	// modenum of 640x480 as a safe default
static int	vid_modenum = -1;	// current video mode, set after mode setting succeeds
static int	vid_maxwidth = 640, vid_maxheight = 480;
/* The largest size the offscreen driver accepts without -force (VID_InitModes).
 * 8192 covers an 8K capture; past it, -force still works as before. */
#define OFFSCREEN_MAX_SIZE	8192
static qboolean	vid_conscale = false;
static int	WRHeight, WRWidth;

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
/* One reserved, reused mode-list slot for a size the display never advertised;
 * see VID_ModeForSize. */
static int	vid_usermode = -1;
/* The windowed drawable size the last mode set came out at: what
 * VID_WriteSizeCvars writes back while windowed.  Not WRWidth/WRHeight, which a
 * drag moves, so that vid_unlock or a failed vid_restart cannot save a dragged
 * size behind vid_saveresize 0's back.  #1270 */
static int	vid_adopted_w, vid_adopted_h;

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

/* Multisampling.  Two separate things, and conflating them was uhexen2-eh1c:
 *
 *   multisample     - samples requested for the WINDOW (default framebuffer).
 *                     Deliberately pinned to 0, see VID_SetMode.
 *   vid_config_fsaa - samples the player asked for.  This is what actually
 *                     drives AA, because the world renders into the scene FBO
 *                     and gl_postprocess.c PP_CreateFBO reads this cvar.
 *   vid_menu_fsaa   - the menu's pending value, applied to the cvar on Apply.
 *
 * VID_SetMode used to write `multisample` back over the cvar, which pinned it
 * to 0 forever and made the multisampled FBO (and the MSAA OIT resolve with it)
 * unreachable.  Keep these three distinct. */
static int	multisample = 0; // do not set this if SDL cannot multisample
static int	vid_menu_fsaa = 0;	/* menu-pending sample count, not yet applied */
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
		   WRWidth, WRHeight, glx, gly, glwidth, glheight);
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
	if (_enable_mouse.integer/* && (modestate == MS_WINDOWED)*/)
	{
		// for consistency, don't show pointer - S.A
		if (paused)
		{
			IN_DeactivateMouse ();
			// IN_ShowMouse ();
		}
		else
		{
			IN_ReactivateMouse ();
			// IN_HideMouse ();
		}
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

#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE void Hexenwail_ResizeCanvas (int css_width, int css_height)
{
	int dw, dh;

	if (!window || css_width <= 0 || css_height <= 0)
		return;

	SDL_SetWindowSize(window, css_width, css_height);
	SDL_SyncWindow(window);
	SDL_GetWindowSizeInPixels(window, &dw, &dh);
	if (dw <= 0 || dh <= 0)
		return;

	if (WRWidth == dw && WRHeight == dh)
		return;

	WRWidth = vid_adopted_w = dw;
	WRHeight = vid_adopted_h = dh;
	vid.width = vid.conwidth = WRWidth;
	vid.height = vid.conheight = WRHeight;
	VID_RecalcInterfaceSize ();
	{
		/* The browser resized us; the player did not ask for anything, so
		 * do not tell them a vid_restart is pending. */
		qboolean saved = vid_internal_change;
		vid_internal_change = true;
		Cvar_SetValueQuick (&vid_config_glx, WRWidth);
		Cvar_SetValueQuick (&vid_config_gly, WRHeight);
		vid_internal_change = saved;
	}
	vid.recalc_refdef = 1;
	glViewport_fp(0, 0, WRWidth, WRHeight);
	Con_SafeDPrintf("[RENDERER] Canvas synchronized: CSS=%dx%d drawable=%dx%d\n",
		       css_width, css_height, WRWidth, WRHeight);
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
	if (vid_config_consize.integer <= 0)
		return;
	vid_consize_recalc = true;
	Cvar_SetValueQuick (&vid_config_consize, w);
	vid_consize_recalc = false;
}

/*
================
VID_ResolveConWidth

The requested console width at a given mode width, in upstream's precedence
order: an explicit width wins, else the multiplier, else 1:1 with the mode.
================
*/
static int VID_ResolveConWidth (int modewidth)
{
	if (vid_config_consize.integer > 0)
		return vid_config_consize.integer;
	if (scr_conscale.value > 0.0f)
		return (int)(modewidth / scr_conscale.value);
	return modewidth;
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
	float	num, denom, a = 1.0f;

	if (scr_pixelaspect.string && *scr_pixelaspect.string)
	{
		if (sscanf (scr_pixelaspect.string, "%f:%f", &num, &denom) == 2)
		{
			if (num != 0.0f && denom != 0.0f)
				a = q_max (0.5f, q_min (num / denom, 2.0f));
		}
		else if (scr_pixelaspect.value != 0.0f)
			a = q_max (0.5f, q_min (scr_pixelaspect.value, 2.0f));
	}
	vid.guipixelaspect = a;

	if (vid.conwidth > 0 && vid.conheight > 0)
	{
		vid.width  = (int)((float)vid.conwidth  / q_max (a, 1.0f));
		vid.height = (int)((float)vid.conheight * q_min (a, 1.0f));
		if (vid.width < 1)  vid.width = 1;
		if (vid.height < 1) vid.height = 1;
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

/* The size a scaled console is fitted to: the mode, unless a windowed window
 * has been dragged off it (#1270), when it is the window as it stands -- in the
 * mode's units, so logical, not pixels.  The browser keeps the mode: its canvas
 * resize has its own path, Hexenwail_ResizeCanvas. */
static void VID_ConBasis (int modenum, int *basew, int *baseh)
{
	*basew = modelist[modenum].width;
	*baseh = modelist[modenum].height;
#ifndef __EMSCRIPTEN__
	if (window && !(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN))
	{
		int	lw = 0, lh = 0;
		if (SDL_GetWindowSize (window, &lw, &lh) && lw > 0 && lh > 0)
		{
			*basew = lw;
			*baseh = lh;
		}
	}
#endif
}

/* modewidth is still what the archived width tracks and what says whether the
 * console is scaled at all, so a drag fits the console to the window without
 * rewriting either. */
static void VID_ConWidth (int modenum)
{
	const int	modewidth = modelist[modenum].width;
	int		basew, baseh;
	int		w, h;

	VID_ConBasis (modenum, &basew, &baseh);

	if (vid_config_consize.integer > 0)
	{
		/* An absolute width, and vid_conscale says whether it is really
		 * in force.  At 1:1 the archived width only tracks the mode, so
		 * honouring it at the next, larger mode would silently re-shrink
		 * a console the player had just put back to full size. */
		if (!vid_conscale)
		{
			VID_StoreConWidth (modewidth);
			return;
		}
		w = vid_config_consize.integer;
	}
	else if (scr_conscale.value > 0.0f)
	{
		/* A ratio needs no such guard -- meaning the same thing at every
		 * mode is the whole reason to have it. */
		w = (int)(basew / scr_conscale.value);
	}
	else
	{
		/* Neither knob set: 1:1, and nothing archived to keep in step.
		 * Leave vid.width/vid.conwidth where the caller put them, which
		 * on a HiDPI backing store is the drawable size rather than
		 * modelist[] width. */
		vid_conscale = false;
		return;
	}

	w &= ~7; /* make it a multiple of eight */
	if (w < MIN_WIDTH)
		w = MIN_WIDTH;
	else if (w > basew)
		w = basew;

	h = w * baseh / basew;
	if (h < MIN_HEIGHT || h > baseh)
	{
		vid_conscale = false;
		VID_StoreConWidth (modewidth);
		return;
	}
	vid.width = vid.conwidth = w;
	vid.height = vid.conheight = h;
	VID_RecalcInterfaceSize ();
	vid_conscale = (w != modewidth);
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
	float	scale;

	if (!vid_initialized || vid_modenum < 0)
		return;

	scale = (float)WRWidth / 640.0f;
	if ((float)WRHeight / 480.0f < scale)
		scale = (float)WRHeight / 480.0f;
	if (scale < 1.0f)
		scale = 1.0f;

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

	if (vid_initialized && vid_modenum >= 0)
	{
		vid.width = vid.conwidth = WRWidth;
		vid.height = vid.conheight = WRHeight;
		VID_RecalcInterfaceSize ();
		/* The player just said what they want; the "do not re-shrink at
		 * a bigger mode" guard is about mode changes, not about this. */
		vid_conscale = true;
		VID_ConWidth (vid_modenum);
		vid.recalc_refdef = 1;
	}

	vid_consize_recalc = false;
}

void VID_ChangeConsize (int dir)
{
	int	w, h;

	switch (dir)
	{
	case -1: /* smaller text */
		w = ((float)vid.conwidth/(float)vid.width + 0.05f) * vid.width; /* use 0.10f increment ?? */
		w &= ~7; /* make it a multiple of eight */
		if (w > modelist[vid_modenum].width)
			w = modelist[vid_modenum].width;
		break;

	case 1: /* bigger text */
		w = ((float)vid.conwidth/(float)vid.width - 0.05f) * vid.width;
		w &= ~7; /* make it a multiple of eight */
		if (w < MIN_WIDTH)
			w = MIN_WIDTH;
		break;

	default:	/* bad key */
		return;
	}

	h = w * modelist[vid_modenum].height / modelist[vid_modenum].width;
	if (h < MIN_HEIGHT)
		return;
	vid.width = vid.conwidth = w;
	vid.height = vid.conheight = h;
	VID_RecalcInterfaceSize ();
	/* The menu's +/- is an explicit width, so it moves the console onto
	 * vid_config_consize and takes scr_conscale out of the picture.  Leaving
	 * the multiplier set would win it back at the next mode change and the
	 * player's adjustment would evaporate. */
	vid_consize_recalc = true;
	Cvar_SetValueQuick (&scr_conscale, 0);
	Cvar_SetValueQuick (&vid_config_consize, vid.conwidth);
	vid_consize_recalc = false;
	vid.recalc_refdef = 1;
	if (vid.conwidth != modelist[vid_modenum].width)
		vid_conscale = true;
	else	vid_conscale = false;
}

float VID_ReportConsize(void)
{
	return (float)modelist[vid_modenum].width/vid.conwidth;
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
	const SDL_DisplayMode	*dm;
	float			par;

	if (vid_pixelaspect.value > 0.0f)
		return vid_pixelaspect.value;

	if (modestate != MS_FULLDIB || !window)
		return 1.0f;

	if (WRWidth <= 0 || WRHeight <= 0)
		return 1.0f;

	dm = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
	if (!dm || dm->w <= 0 || dm->h <= 0)
		return 1.0f;

	par = (((float)dm->w / (float)dm->h) /
	       ((float)WRWidth / (float)WRHeight));

	/* Anything outside this is a mode/desktop pair we have misread rather
	 * than a real display; square is the safer answer than a wrong FOV. */
	if (par < 0.25f || par > 4.0f)
		return 1.0f;

	return par;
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
	if (vid_internal_change || in_mode_set)
		return;
	vid_changed = true;
	if (vid_initialized && !vid_locked)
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

	vid_internal_change = true;
	if (var == &vid_config_fscr)
	{
		Cvar_SetQuick (&vid_fullscreen, vid_config_fscr.integer ? "1" : "0");
		/* Only a fullscreen mode says anything about which kind; staying
		 * windowed leaves the preference where the player left it. */
		if (vid_config_fscr.integer)
			Cvar_SetQuick (&vid_desktopfullscreen,
				       (vid_config_fscr.integer == 1) ? "1" : "0");
	}
	else
	{
		int	fscr = 0;
		if (vid_fullscreen.integer)
			fscr = vid_desktopfullscreen.integer ? 1 : 2;
		Cvar_SetValueQuick (&vid_config_fscr, fscr);
	}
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

	if (!nummodes || !modelist || var->integer < 0 || var->integer >= *nummodes)
		return;

	saved = vid_internal_change;
	vid_internal_change = true;
	Cvar_SetValueQuick (&vid_width, modelist[var->integer].width);
	Cvar_SetValueQuick (&vid_height, modelist[var->integer].height);
	vid_internal_change = saved;
}

/*
=================
VID_ModeForSize

Index of the mode-list entry at this size, or -1.

A size the display never advertised is accepted anyway if it fits inside the
largest one that was, which is how -width/-height has always behaved: an
ultrawide or a letterboxed window is a legitimate thing to ask for and no
driver enumerates one.  ONE slot is reserved for that and reused, because
unlike the command line, `vid_width N; vid_restart` can be typed again with a
different N all evening, and appending each time would walk off the end of the
list -- fmodelist has exactly one entry of slack past MAX_MODE_LIST.
=================
*/
static int VID_ModeForSize (int width, int height)
{
	int	i, limit;

	if (!nummodes || !modelist)
		return -1;

	for (i = 0; i < *nummodes; i++)
	{
		if (modelist[i].width == width && modelist[i].height == height)
			return i;
	}

	if (width < MIN_WIDTH || height < MIN_HEIGHT)
		return -1;
	if ((width > vid_maxwidth || height > vid_maxheight) && !COM_CheckParm("-force"))
		return -1;

	limit = (modelist == fmodelist) ? MAX_MODE_LIST : (int)MAX_STDMODES;
	i = (vid_usermode >= 0) ? vid_usermode : *nummodes;
	if (i > limit)
		return -1;

	modelist[i].width = width;
	modelist[i].height = height;
	modelist[i].halfscreen = 0;
	modelist[i].fullscreen = 1;
	modelist[i].bpp = 32;
	q_snprintf (modelist[i].modedesc, MAX_DESC, "%d x %d (user mode)", width, height);
	if (vid_usermode < 0)
	{
		vid_usermode = i;
		(*nummodes)++;
	}

	return i;
}

/*
=================
VID_RequestSize
VID_WriteSizeCvars

vid_width / vid_height (vid_config_glx / gly) are the windowed request, and
the size an exclusive fullscreen asks the display for.  A fullscreen window's
drawable is the desktop (borderless, or exclusive with no matching display
mode), so writing the drawable back while fullscreen put the desktop size into
the request: the next `vid_fullscreen 0; vid_restart`, and config.cfg, then
came back desktop-sized rather than at the windowed size (GitHub #645).  So
the drawable is adopted only while windowed, where it is what the window got;
fullscreen keeps the running mode's size.
=================
*/
static void VID_RequestSize (qboolean fullscreen, int drawable_w, int drawable_h,
			     int mode_w, int mode_h, int *out_w, int *out_h)
{
	if (fullscreen)
	{
		*out_w = mode_w;
		*out_h = mode_h;
	}
	else
	{
		*out_w = drawable_w;
		*out_h = drawable_h;
	}
}

static void VID_WriteSizeCvars (void)
{
	int	w, h;

	VID_RequestSize ((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0,
			 vid_adopted_w, vid_adopted_h,
			 modelist[vid_modenum].width, modelist[vid_modenum].height,
			 &w, &h);
	Cvar_SetValueQuick (&vid_config_glx, w);
	Cvar_SetValueQuick (&vid_config_gly, h);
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

	if (!window || vid_modenum < 0)
		return;

	vid_internal_change = true;
	VID_WriteSizeCvars ();
	/* Written as vid_fullscreen rather than vid_config_fscr so the mirror
	 * decides borderless-vs-exclusive from the stored preference: whether we
	 * are fullscreen is a fact about the window, but which KIND to use next
	 * time is the player's, and upstream's VID_SyncCvars leaves it alone for
	 * the same reason.  vid_fsaa is left alone too -- nothing here has
	 * changed the sample count, only queued one for the next restart. */
	Cvar_SetQuick (&vid_fullscreen,
		       (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) ? "1" : "0");
	{
		const SDL_DisplayMode *dm =
			SDL_GetCurrentDisplayMode (SDL_GetDisplayForWindow (window));
		if (dm && dm->refresh_rate > 0.0f)
			Cvar_SetValueQuick (&vid_refreshrate,
					    (float)(int)(dm->refresh_rate + 0.5f));
	}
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

/* Apply vsync setting, falling back from adaptive to normal if needed */
static void VID_ApplyVSync (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU())
	{
		RG_SetVSync (vid_vsync.integer);
		return;
	}
#endif
	if (!SDL_GL_SetSwapInterval(vid_vsync.integer))
	{
		if (vid_vsync.integer == -1)
		{
			Con_Printf ("Adaptive vsync not supported, falling back to vsync on\n");
			Cvar_SetQuick(&vid_vsync, "1");
			SDL_GL_SetSwapInterval(1);
		}
	}
}

static float VID_RefreshDelta (float have, float want)
{
	float	d = have - want;
	return (d < 0.0f) ? -d : d;
}

static const char *VID_DriverName (void)
{
	const char *driver = SDL_GetCurrentVideoDriver ();

	if (!driver) return "(unknown)";
	if (!strcmp (driver, "wayland")) return "Wayland";
	if (!strcmp (driver, "x11")) return "X11";
	if (!strcmp (driver, "windows")) return "Windows";
	if (!strcmp (driver, "cocoa")) return "Cocoa";
	if (!strcmp (driver, "kmsdrm")) return "KMSDRM";
	return driver;
}

static void VID_ReportRequest (int modenum)
{
	const vmode_t *mode = &modelist[modenum];
	Con_Diagf (GL, "Requested video mode: %dx%d, %d-bit (mode %d)\n",
		   mode->width, mode->height, mode->bpp, modenum);
}

/* vid_config_fscr applied to the window, for modelist[modenum]: 2 the
 * exclusive mode of that size (borderless where the display has none), 1
 * borderless at the desktop size, 0 windowed.  VID_SetMode's, on a window
 * it has just made, and vid_restart's under -gpu, on the window SDL_GPU
 * already claimed (#340), which may be fullscreen from before: 0 leaves it. */
static void VID_ApplyFullscreen (int modenum)
{
	SDL_DisplayID	display_id;

	/* SDL's offscreen driver has no display to fill, and its EGL surface
	 * keeps the size it was created at while a fullscreen switch still
	 * reports the "desktop" size (1024x768): the frame then drew into a
	 * 640x480 corner of what the engine believed was 1024x768, and
	 * `screenshot` read back the whole of it, garbage included.  Headless
	 * runs stay windowed.  GitHub #401. */
#ifdef __EMSCRIPTEN__
	/* In the browser the page owns the canvas: its size, through
	 * Hexenwail_ResizeCanvas, and fullscreen, on the stage element that also
	 * carries the touch controls.  SDL3's Emscripten backend implements a
	 * fullscreen window as "fill document" -- it moves the canvas to <body>,
	 * fixes it over the whole window and hides every other element -- which
	 * took the page's bar and drawer away for as long as the game ran. */
	if (vid_config_fscr.integer != 0)
	{
		Con_Diagf (GL, "Fullscreen is controlled by the browser.\n");
	}
	else
#endif
	if (vid_config_fscr.integer != 0 && SDL_GetCurrentVideoDriver () &&
	    !strcmp (SDL_GetCurrentVideoDriver (), "offscreen"))
	{
		Con_Diagf (GL, "Offscreen video uses a windowed surface.\n");
	}
	// Handle fullscreen modes after window creation
	else if (vid_config_fscr.integer == 2)
	{
		// Exclusive fullscreen: find matching SDL display mode
		display_id = SDL_GetDisplayForWindow(window);
		{
			int num_modes = 0;
			SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(display_id, &num_modes);
			SDL_DisplayMode *best = NULL;
			if (modes)
			{
				int j;
				/* SDL lists modes highest-refresh-first, so the first
				 * match is already the best one when the player has
				 * expressed no preference.  vid_refreshrate > 0 asks
				 * for a specific rate: take the nearest advertised,
				 * because an exact-match requirement would silently
				 * drop the whole request to borderless on a panel
				 * reporting 59.94 for what its box calls 60. */
				float want = vid_refreshrate.value;
				for (j = 0; j < num_modes; j++)
				{
					if (modes[j]->w != modelist[modenum].width ||
					    modes[j]->h != modelist[modenum].height)
						continue;
					if (!best)
					{
						best = modes[j];
						if (want <= 0.0f)
							break;
						continue;
					}
					if (VID_RefreshDelta(modes[j]->refresh_rate, want) <
					    VID_RefreshDelta(best->refresh_rate, want))
						best = modes[j];
				}
			}
			if (!best || !SDL_SetWindowFullscreenMode (window, best))
			{
				Con_SafePrintf ("WARNING: Exclusive fullscreen at %dx%d is unavailable. Trying borderless fullscreen.\n",
						modelist[modenum].width, modelist[modenum].height);
				SDL_SetWindowFullscreenMode (window, NULL);
			}
			SDL_free (modes);
		}
		if (!SDL_SetWindowFullscreen (window, true))
			Con_SafePrintf ("WARNING: Could not enter fullscreen: %s\n", SDL_GetError ());
		SDL_SyncWindow(window);
	}
	else if (vid_config_fscr.integer == 1)
	{
		// Borderless fullscreen: desktop resolution
		SDL_SetWindowFullscreenMode(window, NULL);
		if (!SDL_SetWindowFullscreen (window, true))
			Con_SafePrintf ("WARNING: Could not enter fullscreen: %s\n", SDL_GetError ());
		SDL_SyncWindow(window);
	}
	else if (vid_config_fscr.integer == 0 && (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN))
	{
		if (!SDL_SetWindowFullscreen (window, false))
			Con_SafePrintf ("WARNING: Could not leave fullscreen: %s\n", SDL_GetError ());
		SDL_SyncWindow(window);
	}
}

/* What the window came out as, adopted: the drawable's pixel size (SDL3
 * HiDPI: not the logical size), the mode, fullscreen or not, the refresh
 * rate, vid.* and the console width.  After VID_SetMode makes a window, and
 * after vid_restart changes one under -gpu (#340). */
static void VID_AdoptWindowSize (int modenum)
{
	int	drawable_w, drawable_h, is_fullscreen;
	float	scale;
	char	scaling[32] = "";

	is_fullscreen = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) ? 1 : 0;

	/* Use drawable pixel size for rendering dimensions.
	 * SDL3 HiDPI: logical size can differ from actual framebuffer size. */
	SDL_GetWindowSizeInPixels(window, &drawable_w, &drawable_h);
	WRWidth = vid_adopted_w = drawable_w;
	WRHeight = vid_adopted_h = drawable_h;

	/* Borderless uses the desktop size by design. For a window compare
	 * window coordinates, not the larger HiDPI framebuffer, to the request. */
	if (!is_fullscreen && !vid_config_fscr.integer)
	{
		int w, h;
		if (SDL_GetWindowSize (window, &w, &h) &&
		    (w != modelist[modenum].width || h != modelist[modenum].height))
			Con_SafePrintf ("WARNING: Requested window size %dx%d is unavailable. Using %dx%d.\n",
					modelist[modenum].width, modelist[modenum].height, w, h);
	}
	scale = SDL_GetWindowDisplayScale (window);
	if (scale > 0)
		q_snprintf (scaling, sizeof(scaling), "%.0f%% scaling, ", 100.0 * scale);

	// set vid_modenum properly and adjust other vars
	vid_modenum = modenum;
	modestate = (is_fullscreen) ? MS_FULLDIB : MS_WINDOWED;
	VID_WriteSizeCvars ();
	if (!is_fullscreen && vid_config_fscr.integer != 0)
		Cvar_SetValueQuick (&vid_config_fscr, 0);
	/* Report the rate we ended up on, not the one that was asked for.  The
	 * mode list carries no refresh rate, so SDL is the only source. */
	{
		const SDL_DisplayMode *dm = SDL_GetCurrentDisplayMode (SDL_GetDisplayForWindow (window));
		if (dm && dm->refresh_rate > 0.0f)
			Cvar_SetValueQuick (&vid_refreshrate, (float)(int)(dm->refresh_rate + 0.5f));
	}
	vid.width = vid.conwidth = WRWidth;
	vid.height = vid.conheight = WRHeight;
	VID_RecalcInterfaceSize ();

	// setup the effective console width
	VID_ConWidth(modenum);
	Con_Infof (GL, "\nVideo: %dx%d, %s%s\n", WRWidth, WRHeight, scaling, VID_DriverName ());
}

/*
================
VID_SaveResize

vid_saveresize 1: a window the player dragged to a new size comes back at it
after a restart.  Ironwail writes vid_width/vid_height from GL_BeginRendering;
so do we, and also point the mode at the new size, because our Display menu
shows the running mode by index where Ironwail's reads the cvars -- otherwise
it would name the size the window had before the drag.  Windowed only: a
fullscreen drawable is the desktop, and writing it back is #645 again.  #1270
================
*/
static void VID_SaveResize (void)
{
	qboolean	saved;
	int		m;

	if (!vid_saveresize.integer || (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN))
		return;
	vid_adopted_w = WRWidth;
	vid_adopted_h = WRHeight;
	saved = vid_internal_change;
	vid_internal_change = true;	/* nothing is pending a vid_restart */
	m = VID_ModeForSize (WRWidth, WRHeight);
	if (m >= 0)
	{
		vid_modenum = m;
		Cvar_SetValueQuick (&vid_mode, m);
	}
	Cvar_SetValueQuick (&vid_config_glx, WRWidth);
	Cvar_SetValueQuick (&vid_config_gly, WRHeight);
	vid_internal_change = saved;
}

/*
================
VID_AdoptFullscreen

Whether the window is fullscreen, re-read after the fact into modestate and
vid_fullscreen, as Ironwail's VID_SyncCvars reads it from the window flags.
Under Wayland the compositor applies fullscreen after VID_SetMode's
SDL_SyncWindow can have returned, so VID_AdoptWindowSize saw a window and took
it for SDL declining fullscreen: a -fullscreen start then saved
vid_fullscreen "0".  SDL3 updates the flag with ENTER_FULLSCREEN /
LEAVE_FULLSCREEN, which in_sdl.c turns into vid.resized.  Written as
vid_fullscreen, not vid_config_fscr, so borderless-vs-exclusive comes from
vid_desktopfullscreen, the player's preference.  #1279
================
*/
static void VID_AdoptFullscreen (void)
{
	qboolean	fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
	qboolean	saved;

	modestate = fs ? MS_FULLDIB : MS_WINDOWED;
	if ((vid_config_fscr.integer != 0) == fs)
		return;
	Con_DPrintf ("Window %s fullscreen\n", fs ? "entered" : "left");
	saved = vid_internal_change;
	vid_internal_change = true;	/* what is running, not a pending request */
	Cvar_SetQuick (&vid_fullscreen, fs ? "1" : "0");
	vid_internal_change = saved;
}

/*
================
VID_AdoptResize

The window's pixel size, adopted after the fact: what VID_AdoptWindowSize does
at mode set, less the mode cvars, which stay the player's request unless
vid_saveresize is set (VID_SaveResize).  Ironwail's GL_BeginRendering does the
same with vid.resized.  Under Wayland at a fractional scale the size adopted at
mode set was the windowed request times the scale (2113x1320 for 1920x1200 at
110%), and nothing re-read it, so GL drew that into the smaller fullscreen
surface and lost the top and right of the frame.  #1258
================
*/
static void VID_AdoptResize (void)
{
	int	dw = 0, dh = 0;

	vid.resized = false;
	if (!window || vid_modenum < 0 || in_mode_set)
		return;
	VID_AdoptFullscreen ();
	SDL_GetWindowSizeInPixels (window, &dw, &dh);
	if (dw <= 0 || dh <= 0)
		return;		/* minimised */
	if (dw == WRWidth && dh == WRHeight)
		return;
	Con_DPrintf ("Window resized: %dx%d -> %dx%d\n", WRWidth, WRHeight, dw, dh);
	WRWidth = dw;
	WRHeight = dh;
	vid.width = vid.conwidth = WRWidth;
	vid.height = vid.conheight = WRHeight;
	VID_RecalcInterfaceSize ();
	VID_SaveResize ();	/* first: it can move the mode the console tracks */
	VID_ConWidth (vid_modenum);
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

/* GL stands aside for SDL_GPU only at startup, only when SDL_GPU has not
 * been tried yet, and never under -gllibrary, which asked for GL by name. */
static qboolean VID_GLFallbackAllowed (void)
{
	return !vid_initialized && !vid_gpu_tried && gl_library == NULL;
}
#endif

static qboolean VID_SetMode (int modenum)
{
	in_mode_set = true;

	// setup the attributes — always 32bpp RGBA8 + D24S8
	SDL_GL_SetAttribute( SDL_GL_RED_SIZE, 8 );
	SDL_GL_SetAttribute( SDL_GL_GREEN_SIZE, 8 );
	SDL_GL_SetAttribute( SDL_GL_BLUE_SIZE, 8 );
	SDL_GL_SetAttribute( SDL_GL_ALPHA_SIZE, 8 );
	SDL_GL_SetAttribute( SDL_GL_DEPTH_SIZE, 24 );
	SDL_GL_SetAttribute( SDL_GL_STENCIL_SIZE, 8 );
	SDL_GL_SetAttribute( SDL_GL_DOUBLEBUFFER, 1 );

#ifdef USE_GLES
	/* WebGL2 = OpenGL ES 3.0 */
	SDL_GL_SetAttribute( SDL_GL_CONTEXT_MAJOR_VERSION, 3 );
	SDL_GL_SetAttribute( SDL_GL_CONTEXT_MINOR_VERSION, 0 );
	SDL_GL_SetAttribute( SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES );
#else
	/* request OpenGL 4.3 compatibility profile — still have some
	 * legacy GL state/enum usage that doesn't work in core profile */
	SDL_GL_SetAttribute( SDL_GL_CONTEXT_MAJOR_VERSION, 4 );
	SDL_GL_SetAttribute( SDL_GL_CONTEXT_MINOR_VERSION, 3 );
	SDL_GL_SetAttribute( SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY );
#endif

	/* Window MSAA is intentionally NOT requested: a multisampled default
	 * framebuffer mis-rendered translucent surfaces (the "glass" screen-door,
	 * uhexen2-zroc).  This says nothing about vid_config_fsaa -- the world
	 * renders into the scene FBO, and PP_CreateFBO allocates that one
	 * multisampled from the cvar, resolving OIT per-sample.  Do NOT copy this
	 * 0 back into vid_config_fsaa; that was uhexen2-eh1c. */
	multisample = 0;

	VID_ReportRequest (modenum);

	// SDL3: SDL_CreateWindow no longer takes x,y position params
	{
		Uint32 wflags = SDL_WINDOW_OPENGL | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#ifdef USE_SDL_GPU
		/* SDL_ClaimWindowForGPUDevice wants a window no GL owns. */
		if (vid_gpu_try)
			wflags &= ~SDL_WINDOW_OPENGL;
#endif
		if (vid_borderless.integer && vid_config_fscr.integer == 0)
			wflags |= SDL_WINDOW_BORDERLESS;
#ifndef __EMSCRIPTEN__
		/* Ironwail's, fullscreen or not, so a window alt-entered back out of
		 * fullscreen can still be dragged.  Not in the browser: SDL would size
		 * a resizable canvas to the page itself, and Hexenwail_ResizeCanvas
		 * owns that. */
		wflags |= SDL_WINDOW_RESIZABLE;
#endif
		window = SDL_CreateWindow("",
					  modelist[modenum].width, modelist[modenum].height,
					  wflags);
	}

	if (!window)
	{
		if (!multisample)
			Sys_Error ("Couldn't set video mode: %s", SDL_GetError());
		else
		{
			Uint32 rflags = SDL_WINDOW_OPENGL | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#ifndef __EMSCRIPTEN__
			rflags |= SDL_WINDOW_RESIZABLE;
#endif

			Con_SafePrintf ("multisample window failed\n");
			multisample = 0;
			SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
			SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, multisample);
#ifdef USE_SDL_GPU
			if (vid_gpu_try)	/* as above: a window no GL owns */
				rflags &= ~SDL_WINDOW_OPENGL;
#endif
			window = SDL_CreateWindow("",
						  modelist[modenum].width, modelist[modenum].height, rflags);
			if (!window)
				Sys_Error ("Couldn't set video mode: %s", SDL_GetError());
		}
	}

#ifndef __EMSCRIPTEN__
	/* Ironwail's floor, so a drag cannot collapse the 2D canvases. */
	SDL_SetWindowMinimumSize (window, 320, 240);
#endif

	// Restore saved window position, or center on first run
	if (vid_config_fscr.integer == 0 && vid_window_x.integer >= 0 && vid_window_y.integer >= 0)
		SDL_SetWindowPosition(window, vid_window_x.integer, vid_window_y.integer);
	else
		SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);

	VID_ApplyFullscreen (modenum);

#ifdef USE_SDL_GPU
	if (vid_gpu_try)
	{
		vid_gpu_try = false;	/* one attempt per process: restart-only (#340) */
		vid_gpu_tried = true;
		if (!RG_CreateDevice(window, vid_vsync.integer))
		{
#ifdef RG_ONLY
			/* macOS has no GL renderer to fall back to (CMakeLists.txt's
			 * APPLE arm): the console above says why the device would not
			 * start. */
			Sys_Error ("SDL_GPU (Metal) could not start, and this build has no other renderer; "
				   "the console log says why");
#endif
			/* GL already failed: going back to it would only loop. */
			if (vid_gl_refused[0])
				Sys_Error ("OpenGL could not start: %s.\n"
					   "SDL_GPU could not start either; the log says why.\n"
					   "Check your graphics driver.\n"
					   "Include qconsole.log (-condebug) in your report.",
					   vid_gl_refused);
			/* Not fatal: the GL renderer is the shipping one, so a box
			 * without a usable SDL_GPU device still plays. */
			Con_SafePrintf ("SDL_GPU unavailable, falling back to OpenGL\n");
			SDL_DestroyWindow(window);
			window = NULL;
#ifdef GL_DLSYM
			if (!GL_OpenLibrary(gl_library))
				Sys_Error ("Unable to load GL library %s", (gl_library != NULL) ? gl_library : SDL_GetError());
#endif
			in_mode_set = false;
			return VID_SetMode (modenum);
		}
	}
	if (!R_GPU())
#endif
	{
	glcontext = SDL_GL_CreateContext(window);
#ifdef USE_SDL_GPU
	if (VID_GLFallbackAllowed () && VID_GLUnusable (vid_gl_refused, sizeof(vid_gl_refused)))
	{
		/* The game still starts where SDL_GPU can draw it (#833). */
		Con_SafePrintf ("OpenGL cannot start: %s; trying SDL_GPU\n", vid_gl_refused);
		if (glcontext)
			SDL_GL_DestroyContext (glcontext);
		glcontext = NULL;
		SDL_DestroyWindow (window);
		window = NULL;
		vid_gpu_try = true;
		in_mode_set = false;
		return VID_SetMode (modenum);
	}
#endif
	if (!glcontext)
	{
		SDL_DestroyWindow(window);
		window = NULL;
		Sys_Error ("Couldn't create gl context: %s", SDL_GetError());
	}
	}

	VID_SetIcon();
	VID_SetWindowTitle (NULL);

	VID_ApplyVSync();

	VID_AdoptWindowSize (modenum);

	if (multisample)
	{
		SDL_GL_GetAttribute(SDL_GL_MULTISAMPLESAMPLES, &multisample);
		Con_Diagf (GL, "Window MSAA samples: %d\n", multisample);
	}

	IN_HideMouse ();

	in_mode_set = false;

	return true;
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
		   WRWidth, WRHeight, vid.width, vid.height);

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

	if (multisample)
	{
		glEnable_fp (GL_MULTISAMPLE_ARB);
		Con_Diagf (GL, "Window anti-aliasing: %dx MSAA\n", multisample);
	}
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
	*width = WRWidth;
	*height = WRHeight;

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

// handle the mouse state when windowed if that's changed
	if (_enable_mouse.integer != enable_mouse /*&& modestate == MS_WINDOWED*/)
	{
		if (_enable_mouse.integer)
			IN_ReactivateMouse ();
		else	IN_DeactivateMouse ();

		enable_mouse = _enable_mouse.integer;
	}

//	if (fullsbardraw)
//		Sbar_Changed();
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
	int	temp;

	if (!window)
		return;

	temp = scr_disabled_for_loading;
	scr_disabled_for_loading = true;

	// restore gamma, reset gamma function pointers
	VID_ShutdownGamma();
	CDAudio_Pause ();
	BGM_Pause ();
	S_ClearBuffer ();

	// Shut down GPU resources before destroying GL context
	GL_PostProcess_Shutdown();
	R_FreeWorldVBO();
	R_FreeSkyStencilVBO();
	R_FreeWorldCull();
	R_HiZ_Shutdown ();
	GL_ImmInvalidateState();
	GL_VBO_Shutdown();
	R_GPU_Particles_Shutdown();
	R_LightCluster_Shutdown();	/* before the shader manager: GL reuses program names */
	R_SSAO_Shutdown ();	/* GitHub #188; GL reuses program names */
	R_WaterReflect_Shutdown ();	/* GitHub #30 */
	R_Shadow_Shutdown ();	/* GitHub #97; likewise */
	GL_Shaders_Shutdown();
	R_Uniforms_Shutdown();
	R_TexBind_Shutdown();
#ifndef USE_GLES
	GL_DeleteFrameResources ();
#endif

	/* Caches that outlive the context and own GL names of their own.  Order
	 * matters: the skybox cache holds gltexture_t * into TexMgr's pool, and
	 * TexMgr_ContextLost empties that pool.  Neither deletes a name -- the
	 * context is about to take them all, and the new one reissues the same
	 * low numbers (issue #205). */
	Sky_ContextLost();
	TexMgr_ContextLost();
	GL_AliasGPUMeshes_ContextLost();
	R_ProfileContextLost();

	// Unload all textures and reset texture counts
	D_ClearOpenGLTextures(0);
	memset (lightmap_textures, 0, sizeof(lightmap_textures));

	// reset all opengl function pointers
	GL_ResetFunctions();

	// Avoid re-registering commands and re-allocating memory
	draw_reinit = true;

	// temporarily disable input devices
	IN_DeactivateMouse();
	IN_ShowMouse ();

	// Kill device and rendering contexts
	SDL_GL_DestroyContext(glcontext);
	SDL_DestroyWindow(window);
	SDL_QuitSubSystem(SDL_INIT_VIDEO);	// also unloads the opengl driver

	// re-init sdl_video, set the mode and re-init opengl
	Con_ResetReport (CON_REPORT_GL);
	if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
		Sys_Error ("Couldn't init video: %s", SDL_GetError());
#ifdef GL_DLSYM
	if (!GL_OpenLibrary(gl_library))
		Sys_Error ("Unable to load GL library %s", (gl_library != NULL) ? gl_library : SDL_GetError());
#endif
	VID_SetMode (newmode);

	// Reload graphics wad file (Draw_PicFromWad writes glpic_t data (sizes,
	// texnums) right on top of the original pic data, so the pic data will
	// be dirty after gl textures are loaded the first time; we need to load
	// a clean version)
	W_LoadWadFile ("gfx.wad");

	// Initialize extensions and default OpenGL parameters
	GL_Init();
	VID_InitGamma();

	/* Re-upload the notexture/nulltexture placeholders and re-point
	 * r_notexture_mip at the new name (issue #205). */
	TexMgr_Init();

	// Reload pre-map pics, fonts, console, etc
	Draw_Init();
	SCR_Init();
	// R_Init() stuff:
	R_InitParticleTexture();
	R_InitExtraTextures ();
	Sbar_Init();
	/* The static set is complete here; the map's textures and the font
	 * overrides come after it (#785). */
	Draw_CheckStaticSet ("VID_ChangeVideoMode");
	vid.recalc_refdef = 1;

	IN_ReInit ();
	ClearAllStates ();
	CDAudio_Resume ();
	BGM_Resume ();

	// Reload model textures and player skins
	Mod_ReloadTextures();
	/* Reload the active skybox off disk: its pixels lived only in the dead
	 * context, so unlike the model textures there is nothing in memory to
	 * re-upload.  After Mod_ReloadTextures, which re-runs R_InitSky and so
	 * re-makes the scrolling sky this may replace. */
	Sky_ContextRestored();
	// rebuild the lightmaps
	GL_BuildLightmaps();
	/* If a level is loaded, rebuild world VBO and GPU cull state — the
	 * old GL handles died with the context. Without this, cull dispatch
	 * fires every frame against stale buffers/programs. */
	if (cl.worldmodel)
	{
		R_BuildWorldVBO ();
		R_BuildSkyStencilVBO ();
#ifndef USE_GLES
		R_BuildWorldCull ();
#endif
	}
	/* The font/conback overrides go last, after every static and the map's
	 * own textures, so none of them lands inside the static set (see
	 * Draw_ApplyExternalFonts).  #785 */
	Draw_ApplyExternalFonts ();
	/* The TextEff images likewise, and for the same reason.  #808 */
	R_TextEff_Apply ();
	// finished reloading all images
	draw_reinit = false;
	scr_disabled_for_loading = temp;
	// apply our gamma
	VID_ShiftPalette(NULL);
}

#ifdef USE_SDL_GPU
/* vid_restart under -gpu (#340; decision 5's "restart-only" was about
 * switching backends, which still is).  There is no context to rebuild: the
 * mode is the window's.  Its size and fullscreen change on the window SDL_GPU
 * already claimed; the swapchain follows the window (SDL re-creates it at the
 * next acquire), the scene targets follow the drawable each frame
 * (RG_BeginFrame's RGF_EnsureScene), and the post-process chain rebuilds when
 * the size it is asked for differs (GL_PostProcess_Begin3D) -- the same path
 * the browser's live canvas resize takes.  Textures, buffers, pipelines and
 * the pre-warm list are untouched. */
static void VID_ChangeVideoMode_GPU (int newmode)
{
	if (!window)
		return;
	if (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN)
	{
		/* a size is a windowed size; fullscreen is re-entered below */
		SDL_SetWindowFullscreen(window, false);
		SDL_SyncWindow(window);
	}
	VID_ReportRequest (newmode);
	SDL_SetWindowSize(window, modelist[newmode].width, modelist[newmode].height);
	SDL_SyncWindow(window);
	VID_ApplyFullscreen (newmode);
	VID_AdoptWindowSize (newmode);
	vid.recalc_refdef = 1;
}
#endif

static void VID_Restart_f (void)
{
	int	newmode;

	if (vid_locked)
	{
		Con_Printf ("Video settings are locked; \"vid_unlock\" to apply them\n");
		return;
	}

	/* vid_width / vid_height are the request; vid_mode is the mode-list
	 * index that satisfies it.  Keep the index when it already does, so the
	 * Display menu (which picks an index, and whose vid_mode write has
	 * already updated the size through VID_ModeCvar_f) lands exactly where
	 * it meant to, while a console `vid_width 1280` still resolves.  Written
	 * in either order the later one wins, because whichever is set second
	 * puts the two out of agreement.
	 *
	 * The one case this cannot see is `vid_mode N` where N is the mode
	 * already running: Cvar_SetQuick returns without calling the callback
	 * when a set changes nothing, so there is no write to notice, and a size
	 * typed earlier still wins.  Retyping the current mode index asks for
	 * nothing, so that is a fair reading, but it is not the obvious one. */
	newmode = vid_mode.integer;
	if (newmode < 0 || newmode >= *nummodes ||
	    modelist[newmode].width != vid_width.integer ||
	    modelist[newmode].height != vid_height.integer)
	{
		newmode = VID_ModeForSize (vid_width.integer, vid_height.integer);
		if (newmode < 0)
		{
			Con_Printf ("%d x %d is not a valid mode\n",
				    vid_width.integer, vid_height.integer);
			Cvar_SetValueQuick (&vid_mode, vid_modenum);
			VID_SyncCvars ();
			return;
		}
		Cvar_SetValueQuick (&vid_mode, newmode);
	}

	Con_Printf ("Re-initializing video:\n");
#ifdef USE_SDL_GPU
	if (R_GPU())
		VID_ChangeVideoMode_GPU (newmode);
	else
#endif
	VID_ChangeVideoMode (newmode);
	VID_SyncCvars ();
}

/*
================
VID_Test_f

vid_restart with a way back.  Ironwail/QuakeSpasm's safety net for the one
failure a player cannot talk their way out of: a mode that comes up black, or
outside what the monitor will display, on a machine where the console they
would fix it from is on that same screen.

The four values are captured BEFORE the restart, not read back after it.
VID_SetMode rewrites vid_config_fscr itself when SDL declines the fullscreen it
was asked for, and a windowed one writes the achieved drawable size over
vid_config_glx and vid_config_gly -- so after the restart there is nothing
left that says what the player had.  vid_mode goes with them because the size cvars alone would not
distinguish two entries of the same size.

SCR_ModalMessage's timeout is what makes this worth having over vid_restart:
five seconds of silence counts as no.
================
*/
static void VID_Test_f (void)
{
	int	old_mode, old_width, old_height, old_fscr;

	if (vid_locked)
	{
		Con_Printf ("Video settings are locked; \"vid_unlock\" to apply them\n");
		return;
	}

	/* Before the restart, not after it.  vid_restart happily restarts into
	 * the mode already running, so without this `vid_test` on its own would
	 * tear the GL context down and build it back up to ask the player
	 * whether they like a change nobody made. */
	if (!vid_changed)
	{
		Con_Printf ("no pending video mode change to test\n");
		return;
	}

	/* What is RUNNING, not what was requested.  vid_width and vid_height
	 * already hold the request by the time this is called -- that is the
	 * whole point of the command -- so reading them here would "revert" to
	 * the very mode being tested.  The mode list is the only honest source,
	 * and vid_config_fscr has to come from here too because VID_SetMode
	 * rewrites it when SDL declines the fullscreen it was asked for. */
	old_mode = vid_modenum;
	old_width = modelist[vid_modenum].width;
	old_height = modelist[vid_modenum].height;
	old_fscr = vid_config_fscr.integer;

	VID_Restart_f ();

	/* Nothing moved after all -- an invalid size, say.  Asking the player to
	 * confirm a change that did not happen is a prompt they cannot answer
	 * wrongly and should not see. */
	if (vid_config_fscr.integer == old_fscr &&
	    modelist[vid_modenum].width == old_width &&
	    modelist[vid_modenum].height == old_height)
		return;

	/* The only caller of SCR_ModalMessage outside the menus.  Where the target
	 * cannot deliver a keypress mid-frame this answers no at once rather than
	 * waiting out the five seconds, so the mode is reverted and the prompt is
	 * never drawn -- the safe outcome, and the only one reachable there, since
	 * VID_Restart_f cannot change a mode in the first place. */
	if (SCR_ModalMessage ("Keep this video mode?\n(y/n -- reverting in 5 seconds)\n", 5.0f))
		return;

	Con_Printf ("Reverting to %d x %d\n", old_width, old_height);
	Cvar_SetValueQuick (&vid_config_fscr, old_fscr);
	/* vid_mode first, then the size.  Restoring the index alone is not
	 * enough: VID_ModeForSize reuses ONE slot for sizes the display never
	 * advertised, so the index can be unchanged while the entry under it now
	 * describes the mode being reverted away from.  Setting the size after
	 * lets VID_Restart_f notice the disagreement and resolve it properly. */
	Cvar_SetValueQuick (&vid_mode, old_mode);
	Cvar_SetValueQuick (&vid_width, old_width);
	Cvar_SetValueQuick (&vid_height, old_height);
	VID_Restart_f ();
}

static int sort_modes (const void *arg1, const void *arg2)
{
	const vmode_t *a1, *a2;
	a1 = (vmode_t *) arg1;
	a2 = (vmode_t *) arg2;

#if 0
	/* low to high bpp ? */
	if (a1->bpp != a2->bpp)
		return a1->bpp - a2->bpp;
#endif
	/* lowres to highres */
	if (a1->width == a2->width)
		return a1->height - a2->height;
	return a1->width - a2->width;
}

static void VID_PrepareModes (void)
{
	int	i, j, k;
	qboolean	not_multiple;

	num_fmodes = 0;
	num_wmodes = 0;

	// Add the standart 4:3 modes to the windowed modes list
	// In an unlikely case that we receive no fullscreen modes,
	// this will be our modes list (kind of...)
	for (i = 0; i < (int)MAX_STDMODES; i++)
	{
		wmodelist[num_wmodes].width = std_modes[i].width;
		wmodelist[num_wmodes].height = std_modes[i].height;
		wmodelist[num_wmodes].halfscreen = 0;
		wmodelist[num_wmodes].fullscreen = 0;
		wmodelist[num_wmodes].bpp = 32;
		q_snprintf (wmodelist[num_wmodes].modedesc, MAX_DESC,
				"%d x %d", std_modes[i].width, std_modes[i].height);
		num_wmodes++;
	}

	// Build fullscreen mode list from SDL3 display mode enumeration
	{
		SDL_DisplayID	*displays;
		int		num_displays = 0;

		displays = SDL_GetDisplays(&num_displays);
		if (displays)
		{
			for (i = 0; i < num_displays; i++)
			{
				int			mode_count = 0;
				SDL_DisplayMode		**modes;

				modes = SDL_GetFullscreenDisplayModes(displays[i], &mode_count);
				if (!modes) continue;

				for (j = 0; j < mode_count && num_fmodes < MAX_MODE_LIST; j++)
				{
					const SDL_DisplayMode *mode = modes[j];

					// avoid multiple listings of the same dimension
					not_multiple = true;
					for (k = 0; k < num_fmodes; ++k)
					{
						if (fmodelist[k].width == mode->w && fmodelist[k].height == mode->h)
						{
							not_multiple = false;
							break;
						}
					}

					// avoid resolutions < 320x240
					if (not_multiple && mode->w >= MIN_WIDTH && mode->h >= MIN_HEIGHT)
					{
						fmodelist[num_fmodes].width = mode->w;
						fmodelist[num_fmodes].height = mode->h;
						fmodelist[num_fmodes].halfscreen = 0;
						fmodelist[num_fmodes].fullscreen = 1;
						fmodelist[num_fmodes].bpp = 32;
						q_snprintf (fmodelist[num_fmodes].modedesc, MAX_DESC, "%d x %d", mode->w, mode->h);
						num_fmodes++;
					}
				}
				SDL_free(modes);
			}
			SDL_free(displays);
		}
	}

	if (!num_fmodes)
	{
		Con_Diagf (GL, "Fullscreen modes: none reported\n");
		modelist = wmodelist;
		nummodes = &num_wmodes;
		/* SDL's offscreen driver has no display at all, so it lists no
		 * modes, and its surface is whatever size the window is created
		 * at.  There is no desktop to fit inside: keep every standard
		 * windowed size and let -width/-height (or vid_width) ask for any
		 * size up to OFFSCREEN_MAX_SIZE, instead of capping a headless run
		 * at 640x480 unless -force is given.  A real display that reports
		 * no modes is unknown territory and keeps the 640x480 cap. */
		if (SDL_GetCurrentVideoDriver () &&
		    !strcmp (SDL_GetCurrentVideoDriver (), "offscreen"))
		{
			vid_maxwidth = vid_maxheight = OFFSCREEN_MAX_SIZE;
			Con_Diagf (GL, "Maximum offscreen size: %dx%d\n", vid_maxwidth, vid_maxheight);
		}
		else
			num_wmodes = RES_640X480 + 1;
		vid_default = RES_640X480;
		Cvar_SetValueQuick (&vid_config_glx, modelist[vid_default].width);
		Cvar_SetValueQuick (&vid_config_gly, modelist[vid_default].height);
		return;
	}

	// At his point, we have a list of valid fullscreen modes:
	// Let's bind to it and use it for windowed modes, as well.
	// The only downside is that if SDL doesn't report any low
	// resolutions to us, we shall not have any for windowed
	// rendering where they would be perfectly legitimate...
	// Since our fullscreen/windowed toggling is instant and
	// doesn't require a vid_restart, switching lists won't be
	// feasible, either. The -width/-height commandline args
	// remain as the user's trusty old friends here.
	nummodes = &num_fmodes;
	modelist = fmodelist;

	// SDL versions older than 1.2.8 have sorting problems
	if (num_fmodes > 1)
		qsort(fmodelist, num_fmodes, sizeof fmodelist[0], sort_modes);

	vid_maxwidth = fmodelist[num_fmodes-1].width;
	vid_maxheight = fmodelist[num_fmodes-1].height;

	// find the 640x480 default resolution. this shouldn't fail
	// at all (for any adapter suporting the VGA/XGA legacy).
	for (i = 0; i < num_fmodes; i++)
	{
		if (fmodelist[i].width == 640 && fmodelist[i].height == 480)
		{
			vid_default = i;
			break;
		}
	}

	if (vid_default < 0)
	{
		// No 640x480? Unexpected, at least today..
		// Easiest thing is to set the default mode
		// as the highest reported one.
		Con_Diagf (GL, "640x480 not listed. Default video mode: %dx%d\n", vid_maxwidth, vid_maxheight);
		vid_default = num_fmodes-1;
	}

	// limit the windowed (standart) modes list to desktop dimensions
	for (i = 0; i < num_wmodes; i++)
	{
		if (wmodelist[i].width > vid_maxwidth || wmodelist[i].height > vid_maxheight)
			break;
	}
	if (i < num_wmodes)
		num_wmodes = i;

	Cvar_SetValueQuick (&vid_config_glx, modelist[vid_default].width);
	Cvar_SetValueQuick (&vid_config_gly, modelist[vid_default].height);
}

static void VID_ListModes_f (void)
{
	int	i;

	Con_Printf ("Maximum allowed mode: %d x %d\n", vid_maxwidth, vid_maxheight);
	Con_Printf ("Windowed modes enabled:\n");
	for (i = 0; i < num_wmodes; i++)
		Con_Printf ("%2d:  %d x %d\n", i, wmodelist[i].width, wmodelist[i].height);
	Con_Printf ("Fullscreen modes enumerated:");
	if (num_fmodes)
	{
		Con_Printf ("\n");
		for (i = 0; i < num_fmodes; i++)
			Con_Printf ("%2d:  %d x %d\n", i, fmodelist[i].width, fmodelist[i].height);
	}
	else
	{
		Con_Printf (" None\n");
	}
}

static void VID_NumModes_f (void)
{
	Con_Printf ("%d video modes in current list\n", *nummodes);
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

	if (!vid_initialized || vid_modenum < 0)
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

	Con_Printf ("mode %d: %d x %d x %d %s\n", vid_modenum,
		    modelist[vid_modenum].width, modelist[vid_modenum].height,
		    depth, screenmode);
	Con_Printf ("drawable  : %d x %d\n", WRWidth, WRHeight);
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
	int	i, temp, width, height;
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
	vid_gpu_try = RG_Requested ();
#endif

	VID_InitPalette (palette);

	vid.numpages = 2;

	// SDL3 always supports multisampling
	sdl_has_multisample = true;

#ifndef __MORPHOS__
	// enable vsync for nvidia geforce or newer - S.A
	if (COM_CheckParm("-sync") || COM_CheckParm("-vsync"))
	{
		putenv(nvidia_env_vsync);
		Con_Diagf (GL, "NVIDIA OpenGL vertical sync: requested\n");
	}
#endif

	// init sdl
	// the first check is actually unnecessary
	if ((SDL_WasInit(SDL_INIT_VIDEO)) == 0)
	{
		if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
			Sys_Error ("Couldn't init video: %s", SDL_GetError());
	}

#ifdef GL_DLSYM
	i = COM_CheckParm("--gllibrary");
	if (i == 0)
		i = COM_CheckParm ("-gllibrary");
	if (i == 0)
		i = COM_CheckParm ("-g");
	if (i && i < com_argc - 1)
		gl_library = com_argv[i+1];
	else
		gl_library = NULL;	// trust SDL's wisdom here

	// load the opengl library -- under -gpu only if SDL_GPU fails (VID_SetMode)
#ifdef USE_SDL_GPU
	if (!vid_gpu_try)
#endif
	if (!GL_OpenLibrary(gl_library))
	{
		/* A library the user named must load.  SDL's own default need not
		 * load this early: SDL_CreateWindow(SDL_WINDOW_OPENGL) loads it
		 * again, and on some setups that later load is the one that works.
		 * Until r34 this branch never ran -- the result was tested the
		 * SDL2 way (== -1), so every failure read as success -- and a
		 * failure here on such a setup cost nothing.  Making it fatal
		 * stopped those setups from starting ("Could not get EGL display"
		 * under Wayland).  So say what failed and carry on: if the window
		 * cannot get GL either, VID_SetMode reports that, with SDL's
		 * error, as it always did. */
		if (gl_library != NULL)
			Sys_Error ("Unable to load GL library %s", gl_library);
		Con_SafePrintf ("SDL could not load the GL library ahead of the window (%s); "
				"it tries again when the window is created\n", SDL_GetError());
	}
#endif

	/* bpp is always 32 — GL 4.3 requires RGBA8 + D24S8 */

	// prepare the modelists, find the actual modenum for vid_default
	VID_PrepareModes();

	// set vid_mode to our safe default first
	Cvar_SetValueQuick (&vid_mode, vid_default);

	// perform an early read of config.cfg
	CFG_ReadCvars (read_vars, num_readvars);

	// windowed mode is default
	// see if the user wants fullscreen
	if (COM_CheckParm("-fullscreen") || COM_CheckParm("-f"))
	{
		Cvar_SetQuick (&vid_config_fscr, "2");	/* exclusive fullscreen */
	}
	else if (COM_CheckParm("-borderless"))
	{
		Cvar_SetQuick (&vid_config_fscr, "1");
	}
	else if (COM_CheckParm("-window") || COM_CheckParm("-w"))
	{
		Cvar_SetQuick (&vid_config_fscr, "0");
	}

	if (vid_config_fscr.integer == 2 && !num_fmodes) // FIXME: see below, as well
		Sys_Error ("No fullscreen modes available at this color depth");

	width = vid_config_glx.integer;
	height = vid_config_gly.integer;

	/* Default to desktop resolution for fullscreen/borderless on first run (640x480 = no saved config) */
	if (vid_config_fscr.integer > 0 && width == 640 && height == 480)
	{
		const SDL_DisplayMode *dm = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
		if (dm)
		{
			width = dm->w;
			height = dm->h;
			Cvar_SetValueQuick (&vid_config_glx, width);
			Cvar_SetValueQuick (&vid_config_gly, height);
		}
	}

	if (vid_config_consize.integer != width)
		vid_conscale = true;

	// user is always right ...
	i = COM_CheckParm("-width");
	if (i && i < com_argc-1)
	{	// FIXME: this part doesn't know about a disaster case
		// like we aren't reported any fullscreen modes.
		width = atoi(com_argv[i+1]);

		i = COM_CheckParm("-height");
		if (i && i < com_argc-1)
			height = atoi(com_argv[i+1]);
		else	// proceed with 4/3 ratio
			height = 3 * width / 4;
	}

	// user requested a mode either from the config or from the
	// command line; VID_ModeForSize scans the list and, failing that,
	// appends a user mode -- the same rule vid_restart now goes through
	i = VID_ModeForSize (width, height);
	if (i >= 0)
	{
		Cvar_SetValueQuick (&vid_mode, i);
	}
	else
	{
		Con_SafePrintf ("WARNING: Requested video mode %dx%d is unavailable. Using %dx%d.\n",
				width, height, modelist[vid_mode.integer].width, modelist[vid_mode.integer].height);
		width = modelist[vid_mode.integer].width;
		height = modelist[vid_mode.integer].height;
	}

	if (!vid_conscale)
		VID_StoreConWidth (width);

	// This will display a bigger hud and readable fonts at high
	// resolutions. The fonts will be somewhat distorted, though
	i = COM_CheckParm("-conwidth");
	if (i != 0 && i < com_argc-1)
	{
		/* An explicit width on the command line is an explicit width: it
		 * goes into the same cvar the console spells scr_conwidth, and
		 * so takes scr_conscale out of the picture for this run.  A zero
		 * here now means what it means everywhere else -- unset. */
		vid_consize_recalc = true;
		Cvar_SetValueQuick (&vid_config_consize, atoi(com_argv[i + 1]));
		if (vid_config_consize.integer > 0)
			Cvar_SetValueQuick (&scr_conscale, 0);
		vid_consize_recalc = false;
	}
	i = VID_ResolveConWidth (width);
	if (i < MIN_WIDTH)	i = MIN_WIDTH;
	else if (i > width)	i = width;
	VID_StoreConWidth (i);
	if (i != width)
		vid_conscale = true;

	/* -fsaa overrides the archived sample count.  It feeds vid_config_fsaa,
	 * not `multisample`: the scene FBO is what gets multisampled now, and the
	 * window request stays at 0 regardless (see VID_SetMode). */
	i = COM_CheckParm ("-fsaa");
	if (i && i < com_argc-1)
		Cvar_SetValueQuick (&vid_config_fsaa, atoi(com_argv[i+1]));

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
	//set the mode
	VID_SetMode (vid_mode.integer);
	ClearAllStates ();

	GL_SetupLightmapFmt();
	GL_Init ();
	VID_InitGamma();
	VID_InitMouseCursors();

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
	GL_PostProcess_Shutdown();
	VID_ShutdownGamma();

	/* Save window position for next session */
	if (window && modestate == MS_WINDOWED)
	{
		int wx, wy;
		SDL_GetWindowPosition(window, &wx, &wy);
		Cvar_SetValueQuick(&vid_window_x, wx);
		Cvar_SetValueQuick(&vid_window_y, wy);
	}

	if (glcontext)
		SDL_GL_DestroyContext(glcontext);
#ifdef USE_SDL_GPU
	RG_Shutdown ();	/* releases the window before it is destroyed below */
#endif

	for (int i = 0; i < MCURSOR_COUNT; i++)
	{
		if (vid_cursors[i])
			SDL_DestroyCursor(vid_cursors[i]);
		vid_cursors[i] = NULL;
	}

	if (window)
		SDL_DestroyWindow(window);

	SDL_QuitSubSystem(SDL_INIT_VIDEO);
}


#ifndef __EMSCRIPTEN__
/* Apply the selected windowed/borderless mode in place. Only Alt+Enter
 * derives its target by inverting the window's current state. */
static void VID_ApplyWindowMode (void)
{
	qboolean toggled;

	S_ClearBuffer ();

	if (vid_menu_fs == 1)	/* borderless */
	{
		toggled = SDL_SetWindowFullscreenMode(window, NULL) &&
			SDL_SetWindowFullscreen(window, true);
	}
	else	/* windowed */
	{
		toggled = SDL_SetWindowFullscreen(window, false);
	}

	if (toggled)
	{
		int dw, dh;
		qboolean saved = vid_internal_change;
		SDL_SyncWindow(window);

		if (vid_menu_fs == 0)
		{
			SDL_SetWindowSize(window, modelist[vid_modenum].width,
						 modelist[vid_modenum].height);
			SDL_SyncWindow(window);
		}

		SDL_GetWindowSizeInPixels(window, &dw, &dh);
		WRWidth = vid_adopted_w = dw;
		WRHeight = vid_adopted_h = dh;
		vid.width = vid.conwidth = WRWidth;
		vid.height = vid.conheight = WRHeight;
		VID_RecalcInterfaceSize ();
		/* This change is already live; don't arm vid_test or print a
		 * reminder that it still needs vid_restart. */
		vid_internal_change = true;
		VID_WriteSizeCvars ();
		Cvar_SetValueQuick(&vid_config_fscr, vid_menu_fs);
		vid_internal_change = saved;
		modestate = (vid_menu_fs > 0) ? MS_FULLDIB : MS_WINDOWED;
		vid.recalc_refdef = 1;
		glViewport_fp(0, 0, WRWidth, WRHeight);

		/* Toggled from the Display menu: the pointer stays with whoever
		 * holds it there, captured or free, in either window mode.  This
		 * used to capture on the way to fullscreen whenever the menu flag
		 * was set, which killed the menu's hover (#91). */
		if (Key_GetDest () & key_menu)
			IN_MenuPointerFollowDest ();
	}
	else
	{
		Con_Printf ("SDL_SetWindowFullscreen failed\n");
	}
}
#endif

/*
================
VID_ToggleFullscreen
Handles switching between fullscreen/windowed modes
and brings the mouse to a proper state afterwards
================
*/
void VID_ToggleFullscreen (void)
{
	if (!window) return;
#ifdef __EMSCRIPTEN__
	/* The page owns fullscreen (see VID_SetMode); ask it, rather than have
	 * SDL fill the document.  A toggle of the page's real state, not a set
	 * from vid_menu_fs: Alt+Enter arrives here without touching it, and the
	 * browser's own Esc leaves fullscreen without telling the engine.
	 * web/app.js defines the hook. */
	EM_ASM({
		if (Module.hexenwailToggleFullscreen)
			Module.hexenwailToggleFullscreen();
	});
#else
	/* Alt+Enter doesn't step the menu first. Never apply a stale staged
	 * exclusive choice as if it were an instant windowed switch. */
	vid_menu_fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) ? 0 : 1;
	VID_ApplyWindowMode ();
#endif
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

static int	vid_menunum;
static int	vid_cursor;
static qboolean	need_apply;
static qboolean	vid_menu_firsttime = true;

// Aspect ratio filter for the video menu
typedef struct {
	const char	*name;
	int		num;	// numerator (0 = "All", no filter)
	int		den;	// denominator
} aspect_t;

static const aspect_t vid_aspects[] = {
	{ "All",	0,	0  },
	{ "4:3",	4,	3  },
	{ "5:4",	5,	4  },
	{ "16:9",	16,	9  },
	{ "16:10",	16,	10 },
	{ "21:9",	21,	9  },
	{ "32:9",	32,	9  },
};
#define NUM_ASPECTS	(int)(sizeof(vid_aspects) / sizeof(vid_aspects[0]))

static int	vid_menu_aspect;	// index into vid_aspects[]

static qboolean VID_ModeMatchesAspect (int mode_idx)
{
	int w, h, aspect_num, aspect_den;

	if (vid_menu_aspect == 0)	// "All"
		return true;

	w = modelist[mode_idx].width;
	h = modelist[mode_idx].height;
	aspect_num = vid_aspects[vid_menu_aspect].num;
	aspect_den = vid_aspects[vid_menu_aspect].den;

	// Cross-multiply to avoid floating point: w/h == num/den
	// Use a small tolerance: abs(w*den - h*num) <= h
	// This allows ~1 pixel of rounding per scanline
	return (abs(w * aspect_den - h * aspect_num) <= h);
}

// Find the next mode matching the current aspect ratio in the given direction.
// Returns -1 if no matching mode exists.
static int VID_FindNextFilteredMode (int from, int dir)
{
	int i = from + dir;

	while (i >= 0 && i < *nummodes)
	{
		if (VID_ModeMatchesAspect(i))
			return i;
		i += dir;
	}
	return -1;
}

// Snap vid_menunum to nearest matching mode when aspect filter changes
static void VID_SnapToFilteredMode (void)
{
	int lo, hi;

	if (vid_menu_aspect == 0)
		return;	// "All" — keep current selection

	if (VID_ModeMatchesAspect(vid_menunum))
		return;	// already matches

	// Search outward from current position
	lo = VID_FindNextFilteredMode(vid_menunum, -1);
	hi = VID_FindNextFilteredMode(vid_menunum, +1);

	if (hi >= 0)
		vid_menunum = hi;
	else if (lo >= 0)
		vid_menunum = lo;
	// else: no modes match this aspect, keep current
}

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
		vid_menunum = vid_modenum;
		vid_menu_fs = vid_config_fscr.integer;
		vid_menu_aspect = 0;	// "All"
		vid_menu_fsaa = vid_config_fsaa.integer;
		vid_cursor = (num_fmodes) ? 0 : VID_RESOLUTION;
		vid_menu_firsttime = false;
	}

	need_apply = VID_MenuNeedApply ();

	M_Print (76, 92 + 8*VID_FULLSCREEN, "Window Mode   :");
	M_PrintWhite (76+16*8, 92 + 8*VID_FULLSCREEN,
		vid_menu_fs == 2 ? "Fullscreen" : vid_menu_fs == 1 ? "Borderless" : "Windowed");

	M_Print (76, 92 + 8*VID_ASPECT, "Aspect Ratio  :");
	M_PrintWhite (76+16*8, 92 + 8*VID_ASPECT, vid_aspects[vid_menu_aspect].name);

	M_Print (76, 92 + 8*VID_RESOLUTION, "Resolution    :");
	if (vid_menunum == vid_modenum)
		M_PrintWhite (76+16*8, 92 + 8*VID_RESOLUTION, modelist[vid_menunum].modedesc);
	else
		M_Print (76+16*8, 92 + 8*VID_RESOLUTION, modelist[vid_menunum].modedesc);

	M_Print (76, 92 + 8*VID_MULTISAMPLE, "Antialiasing  :");
	if (sdl_has_multisample)
	{
		if (vid_menu_fsaa == vid_config_fsaa.integer)
			M_PrintWhite (76+16*8, 92 + 8*VID_MULTISAMPLE, va("%d",vid_menu_fsaa));
		else
			M_Print (76+16*8, 92 + 8*VID_MULTISAMPLE, va("%d",vid_menu_fsaa));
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
	switch (key)
	{
	case K_ESCAPE:
		vid_cursor = (num_fmodes) ? 0 : VID_RESOLUTION;
		M_Menu_Options_f ();
		break;

	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		vid_cursor--;
		if (vid_cursor < 0)
		{
			vid_cursor = (need_apply) ? VID_ITEMS-1 : VID_BLANKLINE-1;
		}
		else if (vid_cursor == VID_BLANKLINE)
		{
			vid_cursor--;
		}
		break;

	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		vid_cursor++;
		if (vid_cursor >= VID_ITEMS)
		{
			vid_cursor = (num_fmodes) ? 0 : VID_RESOLUTION;
			break;
		}
		if (vid_cursor >= VID_BLANKLINE)
		{
			if (need_apply)
			{
				if (vid_cursor == VID_BLANKLINE)
					vid_cursor++;
			}
			else
			{
				vid_cursor = (num_fmodes) ? 0 : VID_RESOLUTION;
			}
		}
		break;

	case K_ENTER:
		switch (vid_cursor)
		{
		case VID_RESET:
			vid_menu_fs = vid_config_fscr.integer;
			vid_menunum = vid_modenum;
			vid_menu_fsaa = vid_config_fsaa.integer;
			vid_cursor = (num_fmodes) ? 0 : VID_RESOLUTION;
			break;
		case VID_APPLY:
			if (need_apply)
				VID_MenuApply ();
			vid_cursor = (num_fmodes) ? 0 : VID_RESOLUTION;
			break;
		}
		return;

	case K_LEFTARROW:
		switch (vid_cursor)
		{
		case VID_FULLSCREEN:
			VID_MenuAdjustWindowMode(-1);
			break;
		case VID_ASPECT:
			S_LocalSound ("raven/menu1.wav");
			vid_menu_aspect--;
			if (vid_menu_aspect < 0)
				vid_menu_aspect = NUM_ASPECTS - 1;
			VID_SnapToFilteredMode();
			break;
		case VID_RESOLUTION:
		{
			int next = VID_FindNextFilteredMode(vid_menunum, -1);
			if (next >= 0)
			{
				S_LocalSound ("raven/menu1.wav");
				vid_menunum = next;
			}
			break;
		}
		case VID_MULTISAMPLE:
			VID_MenuAdjustMultisample(-1);
			break;
		case VID_VSYNC:
			if (vid_vsync.integer == 1)
				Cvar_SetQuick (&vid_vsync, "0");
			else if (vid_vsync.integer == 0)
				Cvar_SetQuick (&vid_vsync, "-1");
			else
				Cvar_SetQuick (&vid_vsync, "1");
			VID_ApplyVSync();
			break;
		case VID_TEXFILTER:
			/* toggle between Classic (nearest+mipmap) and Smooth (trilinear) */
			Cvar_Set ("gl_texturemode", (gl_filter_idx <= 2) ?
				"GL_LINEAR_MIPMAP_LINEAR" : "GL_NEAREST_MIPMAP_LINEAR");
			break;
		case VID_ANISOTROPY:
			if (gl_max_anisotropy >= 2)
			{
				int av = (int)gl_texture_anisotropy.value;
				av = (av <= 1) ? (int)gl_max_anisotropy : av / 2;
				Cvar_SetValueQuick(&gl_texture_anisotropy, av);
			}
			break;
		}
		return;

	case K_RIGHTARROW:
		switch (vid_cursor)
		{
		case VID_FULLSCREEN:
			VID_MenuAdjustWindowMode(1);
			break;
		case VID_ASPECT:
			S_LocalSound ("raven/menu1.wav");
			vid_menu_aspect++;
			if (vid_menu_aspect >= NUM_ASPECTS)
				vid_menu_aspect = 0;
			VID_SnapToFilteredMode();
			break;
		case VID_RESOLUTION:
		{
			int next = VID_FindNextFilteredMode(vid_menunum, +1);
			if (next >= 0)
			{
				S_LocalSound ("raven/menu1.wav");
				vid_menunum = next;
			}
			break;
		}
		case VID_MULTISAMPLE:
			VID_MenuAdjustMultisample(+1);
			break;
		case VID_VSYNC:
			if (vid_vsync.integer == 0)
				Cvar_SetQuick (&vid_vsync, "1");
			else if (vid_vsync.integer == 1)
				Cvar_SetQuick (&vid_vsync, "-1");
			else
				Cvar_SetQuick (&vid_vsync, "0");
			VID_ApplyVSync();
			break;
		case VID_TEXFILTER:
			Cvar_Set ("gl_texturemode", (gl_filter_idx <= 2) ?
				"GL_LINEAR_MIPMAP_LINEAR" : "GL_NEAREST_MIPMAP_LINEAR");
			break;
		case VID_ANISOTROPY:
			if (gl_max_anisotropy >= 2)
			{
				int av = (int)gl_texture_anisotropy.value * 2;
				if (av > (int)gl_max_anisotropy) av = 1;
				if (av < 1) av = 2;
				Cvar_SetValueQuick(&gl_texture_anisotropy, av);
			}
			break;
		}
		return;

	default:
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
	vid_menunum = vid_modenum;
	vid_menu_fs = vid_config_fscr.integer;
	vid_menu_aspect = 0;
	vid_menu_fsaa = vid_config_fsaa.integer;
}

qboolean VID_MenuWindowModePending (void)
{
	/* A successful live toggle writes the mode back immediately. Any
	 * remaining difference, including a refused SDL toggle, needs Apply. */
	return vid_menu_fs != vid_config_fscr.integer;
}

qboolean VID_MenuNeedApply (void)
{
	return VID_MenuWindowModePending () || vid_menunum != vid_modenum ||
		vid_menu_fsaa != vid_config_fsaa.integer;
}

void VID_MenuApply (void)
{
	if (!vid_locked)
	{
		qboolean saved = vid_internal_change;
		vid_internal_change = true;	/* restarting now, not a pending request */
		Cvar_SetValueQuick (&vid_mode, vid_menunum);
		Cvar_SetValueQuick (&vid_config_fscr, vid_menu_fs);
		Cvar_SetValueQuick (&vid_config_fsaa, vid_menu_fsaa);
		vid_internal_change = saved;
	}
	VID_Restart_f ();
}

void VID_MenuReset (void)
{
	vid_menu_fs = vid_config_fscr.integer;
	vid_menunum = vid_modenum;
	vid_menu_fsaa = vid_config_fsaa.integer;
}

const char *VID_MenuGetResolution (qboolean *is_current)
{
	*is_current = (vid_menunum == vid_modenum);
	return modelist[vid_menunum].modedesc;
}

const char *VID_MenuGetAspect (void)
{
	return vid_aspects[vid_menu_aspect].name;
}

int VID_MenuGetWindowMode (void)
{
#ifdef __EMSCRIPTEN__
	/* The page can leave fullscreen (Esc) or decline the request. */
	return EM_ASM_INT({
		return (document.fullscreenElement || document.webkitFullscreenElement) ? 1 : 0;
	});
#else
	return vid_menu_fs;
#endif
}

int VID_MenuGetMultisample (qboolean *is_current, qboolean *available)
{
	/* Availability is the scene FBO's, not the window's: the driver has to be
	 * able to allocate a multisampled renderbuffer at >1 sample. */
	*available = sdl_has_multisample && (gl_max_samples > 1);
	*is_current = (vid_menu_fsaa == vid_config_fsaa.integer);
	return vid_menu_fsaa;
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

#ifndef __EMSCRIPTEN__
/* Only a direct step between live windowed and borderless modes can
 * toggle in place. Cycling through exclusive must not switch a window
 * whose current mode is different from the previous menu selection. */
static qboolean VID_MenuStepWindowMode (int dir)
{
	qboolean direct = !VID_MenuWindowModePending () && vid_menu_fs != 2;

	vid_menu_fs += dir;
	if (vid_menu_fs < 0) vid_menu_fs = 2;
	if (vid_menu_fs > 2) vid_menu_fs = 0;
	if (!direct || vid_menu_fs == 2 || !window)
		return false;

	/* A console change can stage vid_config_fscr without a restart. If
	 * the new selection is already live, just bring the cvars back in
	 * sync; don't resize a window the player may have dragged. */
	VID_AdoptFullscreen ();
	return vid_config_fscr.integer != 2 && VID_MenuWindowModePending ();
}
#endif

void VID_MenuAdjustWindowMode (int dir)
{
#ifdef __EMSCRIPTEN__
	/* The browser only offers the page's fullscreen toggle, never an
	 * exclusive mode that a video restart could apply. */
	(void)dir;
	VID_ToggleFullscreen ();
#else
	if (VID_MenuStepWindowMode (dir))
		VID_ApplyWindowMode ();
#endif
}

void VID_MenuAdjustAspect (int dir)
{
	vid_menu_aspect += dir;
	if (vid_menu_aspect < 0)
		vid_menu_aspect = NUM_ASPECTS - 1;
	if (vid_menu_aspect >= NUM_ASPECTS)
		vid_menu_aspect = 0;
	VID_SnapToFilteredMode();
}

void VID_MenuAdjustResolution (int dir)
{
	int next = VID_FindNextFilteredMode(vid_menunum, dir);
	if (next >= 0)
		vid_menunum = next;
}

/* Standard MSAA steps. Filtered against GL_MAX_SAMPLES at runtime so the
 * menu cycle only exposes counts the driver can actually allocate. */
static const int msaa_steps[] = { 0, 2, 4, 8, 16, 32 };
#define NUM_MSAA_STEPS	(int)(sizeof(msaa_steps) / sizeof(msaa_steps[0]))

void VID_MenuAdjustMultisample (int dir)
{
	int i, cur, max_step;

	if (!sdl_has_multisample)
		return;

	/* clamp the upper bound by what the GL implementation reports */
	max_step = 0;
	for (i = 0; i < NUM_MSAA_STEPS; i++)
	{
		if (msaa_steps[i] <= gl_max_samples)
			max_step = i;
	}

	/* find current step (snap up to next supported value if the pending count
	 * isn't on a canonical step — handles arbitrary cfg values) */
	cur = 0;
	for (i = 0; i <= max_step; i++)
	{
		if (msaa_steps[i] <= vid_menu_fsaa)
			cur = i;
	}

	cur += dir;
	if (cur < 0) cur = 0;
	if (cur > max_step) cur = max_step;

	vid_menu_fsaa = msaa_steps[cur];
}

void VID_MenuAdjustVSync (int dir)
{
	if (dir < 0)
	{
		if (vid_vsync.integer == 1) Cvar_SetQuick(&vid_vsync, "0");
		else if (vid_vsync.integer == 0) Cvar_SetQuick(&vid_vsync, "-1");
		else Cvar_SetQuick(&vid_vsync, "1");
	}
	else
	{
		if (vid_vsync.integer == 0) Cvar_SetQuick(&vid_vsync, "1");
		else if (vid_vsync.integer == 1) Cvar_SetQuick(&vid_vsync, "-1");
		else Cvar_SetQuick(&vid_vsync, "0");
	}
	VID_ApplyVSync();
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

