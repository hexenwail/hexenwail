/* SPDX-License-Identifier: GPL-2.0-or-later
 * Deterministic display traces. Run unchanged against frozen gl_vidsdl.c
 * and against the live video adapter linked to the Rust policy. */
#include <assert.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "platform_window.h"

#define USE_SDL_GPU 1
#define GL_DLSYM 1
#define EMSCRIPTEN_KEEPALIVE
#define EM_ASM(...) puts("page-toggle")
#define true 1
#define false 0
typedef int qboolean;
typedef int Uint32, SDL_WindowFlags, SDL_DisplayID;
typedef enum { MS_UNINIT, MS_WINDOWED, MS_FULLDIB } modestate_t;
typedef struct { int w, h; float refresh_rate; } SDL_DisplayMode;
typedef struct { int integer; float value; const char *name, *string; } cvar_t;
static struct { int width, height, conwidth, conheight, resized, recalc_refdef; float guipixelaspect; } vid;
static struct { void *worldmodel; } cl;
static modestate_t modestate;
static int vid_initialized, in_mode_set, vid_consize_recalc, gl_max_samples, sdl_has_multisample;
static cvar_t vid_width, vid_height, vid_config_glx, vid_config_gly, vid_config_fscr, vid_config_fsaa;
static cvar_t vid_fullscreen, vid_desktopfullscreen, vid_refreshrate, vid_mode, vid_vsync, vid_borderless;
static cvar_t vid_window_x, vid_window_y, vid_config_consize, scr_conscale, vid_saveresize;
static cvar_t vid_pixelaspect, scr_pixelaspect;
static int scr_disabled_for_loading, draw_reinit, lightmap_textures[2];
static int *window, *glcontext, *vid_cursors[3];
static int com_argc;
static const char *com_argv[16], *gl_library, *driver;
static char vid_gl_refused[256];
static int lw, lh, dw, dh, fs, reject, reject_mode, reject_window, no_logical, refuse_context;
static int reject_gpu, reject_gl, reject_load, reject_init, gpu, keep, logical_scale;
static int displays[] = {0, 1}, ndisplays, count[2];
static SDL_DisplayMode advertised[160], desktop = {1920, 1080, 59.94f};
static SDL_DisplayMode *display[2][160];
static const SDL_DisplayMode *exclusive;
static jmp_buf failure;

enum {
	SDL_WINDOW_FULLSCREEN = 1, SDL_WINDOW_RESIZABLE = 2, SDL_WINDOW_OPENGL = 4,
	SDL_WINDOW_HIGH_PIXEL_DENSITY = 8, SDL_WINDOW_BORDERLESS = 16,
	SDL_WINDOWPOS_CENTERED = -1, SDL_INIT_VIDEO = 8, MCURSOR_COUNT = 3,
	SDL_GL_RED_SIZE, SDL_GL_GREEN_SIZE, SDL_GL_BLUE_SIZE, SDL_GL_ALPHA_SIZE,
	SDL_GL_DEPTH_SIZE, SDL_GL_STENCIL_SIZE, SDL_GL_DOUBLEBUFFER, SDL_GL_CONTEXT_MAJOR_VERSION,
	SDL_GL_CONTEXT_MINOR_VERSION, SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES,
	SDL_GL_CONTEXT_PROFILE_COMPATIBILITY, SDL_GL_MULTISAMPLEBUFFERS, SDL_GL_MULTISAMPLESAMPLES
};
#define q_max(a,b) ((a) > (b) ? (a) : (b))
#define q_min(a,b) ((a) < (b) ? (a) : (b))
static int q_snprintf (char *buffer, size_t length, const char *format, ...)
{
	va_list args;
	va_start (args, format);
	int n = vsnprintf (buffer, length, format, args);
	va_end (args);
	return n;
}
#define Con_Printf printf
#define Con_SafePrintf printf
#define Con_DPrintf printf
#define Con_SafeDPrintf printf
#define Con_Diagf(tag, ...) printf(__VA_ARGS__)
#define Con_Infof(tag, ...) printf(__VA_ARGS__)
#define VID_SetIcon() puts("icon")
#define VID_SetWindowTitle(t) puts("title")
#define IN_HideMouse() puts("hide")
#define IN_MenuPointerFollowDest() puts("pointer")
#define Key_GetDest() 1
#define key_menu 1
#define glViewport_fp(x,y,w,h) printf("viewport:%dx%d\n",w,h)
#define SCR_ModalMessage(s,t) (printf("confirm:%.1f\n",(double)(t)),keep)
#define SDL_GetError() "display error"
static const char *SDL_GetCurrentVideoDriver (void) { return driver; }
#define SDL_GetPrimaryDisplay() 0
#define SDL_GetDisplayForWindow(w) 0
#define SDL_GetDesktopDisplayMode(d) (&desktop)
#define SDL_GetCurrentDisplayMode(d) (&desktop)
#define SDL_GetWindowDisplayScale(w) ((float)logical_scale)
static int SDL_GetWindowFlags (int *win) { assert (win); return fs; }
static void SDL_GetWindowSizeInPixels (int *win, int *x, int *y)
{
	assert (win); *x = dw; *y = dh;
}
static int SDL_GetWindowSize (int *win, int *x, int *y)
{
	assert (win); *x = lw; *y = lh; return !no_logical;
}
#define SDL_GetWindowPosition(w,x,y) (*(x)=50, *(y)=60)
#define SDL_SetWindowMinimumSize(w,x,y) printf("minimum:%dx%d\n",x,y)
#define SDL_SetWindowPosition(w,x,y) printf("position:%d,%d\n",x,y)
#define SDL_SetWindowSize(w,x,y) Resize(x,y)
#define SDL_SetWindowFullscreen(w,f) Fullscreen(f)
#define SDL_SetWindowFullscreenMode(w,m) Select(m)
#define SDL_SyncWindow(w) puts("sync")
static int *SDL_GetDisplays (int *n)
{
	*n = ndisplays;
	return ndisplays ? displays : NULL;
}
static SDL_DisplayMode **SDL_GetFullscreenDisplayModes (int id, int *n)
{
	*n = count[id];
	return count[id] ? display[id] : NULL;
}
#define SDL_free(p) ((void)(p))
#define SDL_CreateWindow(name,x,y,flags) Create(x,y,flags)
#define SDL_DestroyWindow(win) puts("destroy-window")
#define SDL_GL_CreateContext(w) (puts("context"),refuse_context?NULL:&dw)
#define SDL_GL_DestroyContext(ctx) puts("destroy-context")
#define SDL_GL_SetAttribute(k,v) printf("attribute:%d=%d\n",k,v)
#define SDL_GL_GetAttribute(k,v) printf("attribute:%d=%d\n",k,*(v))
#define SDL_GL_SetSwapInterval(i) Swap(i)
static int already_initialized;
#define SDL_WasInit(v) already_initialized
#define SDL_InitSubSystem(v) (puts("init-video"),!reject_init)
#define SDL_QuitSubSystem(v) puts("quit-video")
#define SDL_DestroyCursor(c) puts("destroy-cursor")
#define GL_OpenLibrary(lib) (printf("load-library:%s\n",(lib)?(lib):"default"),!reject_load)
static const char *VID_GLUnusable (char *why, size_t length)
{
	puts ("probe-context");
	if (!reject_gl && glcontext) return NULL;
	q_snprintf (why, length, "unavailable");
	return why;
}
#ifdef USE_SDL_GPU
#define R_GPU() gpu
#define RG_SetVSync(i) printf("gpu-sync:%d\n",i)
#define RG_CreateDevice(win,i) (printf("device:%d\n",i),gpu=!reject_gpu)
#define RG_Shutdown() puts("release-device")
#endif

static _Noreturn void Sys_Error (const char *fmt, ...)
{
	va_list args;
	va_start (args, fmt);
	vprintf (fmt, args);
	va_end (args);
	puts (" [fatal]");
	longjmp (failure, 1);
}

static void Resize (int width, int height)
{
	printf ("resize:%dx%d\n", width, height);
	lw = width; lh = height;
	dw = lw * logical_scale; dh = lh * logical_scale;
}

static int *Create (int width, int height, int flags)
{
	printf ("create:%dx%d:%d\n", width, height, flags);
	if (reject_window) return NULL;
	Resize (width, height);
	fs = 0;
	return &lw;
}

static int Select (const SDL_DisplayMode *mode)
{
	printf ("select:%.2f\n", mode ? mode->refresh_rate : 0.0);
	if (mode && reject_mode) return 0;
	exclusive = mode;
	return 1;
}

static int Fullscreen (int value)
{
	printf ("fullscreen:%d\n", value);
	if (reject) return 0;
	fs = value;
	dw = fs ? (exclusive ? exclusive->w : desktop.w) : lw * logical_scale;
	dh = fs ? (exclusive ? exclusive->h : desktop.h) : lh * logical_scale;
	return 1;
}

static int Swap (int interval)
{
	printf ("swap:%d\n", interval);
	return interval != -1;
}

int COM_CheckParm (const char *key)
{
	for (int i=1; i<com_argc; ++i)
		if (com_argv[i] && !strcmp (com_argv[i], key)) return i;
	return 0;
}

/* Record engine calls, including the order in which old GL resources die,
 * game assets are reloaded and input and audio resume. */
#define EVENT(name) static void name (void) { puts (#name); }
EVENT(VID_ShutdownGamma) EVENT(CDAudio_Pause) EVENT(BGM_Pause) EVENT(S_ClearBuffer)
EVENT(GL_PostProcess_Shutdown) EVENT(R_FreeWorldVBO) EVENT(R_FreeSkyStencilVBO)
EVENT(R_FreeWorldCull) EVENT(R_HiZ_Shutdown) EVENT(GL_ImmInvalidateState)
EVENT(GL_VBO_Shutdown) EVENT(R_GPU_Particles_Shutdown) EVENT(R_LightCluster_Shutdown)
EVENT(R_SSAO_Shutdown) EVENT(R_WaterReflect_Shutdown) EVENT(R_Shadow_Shutdown)
EVENT(GL_Shaders_Shutdown) EVENT(R_Uniforms_Shutdown) EVENT(R_TexBind_Shutdown)
#ifndef USE_GLES
EVENT(GL_DeleteFrameResources) EVENT(R_BuildWorldCull)
#endif
EVENT(Sky_ContextLost) EVENT(TexMgr_ContextLost) EVENT(GL_AliasGPUMeshes_ContextLost)
EVENT(R_ProfileContextLost) EVENT(GL_ResetFunctions) EVENT(IN_DeactivateMouse) EVENT(IN_ShowMouse)
EVENT(GL_Init) EVENT(VID_InitGamma) EVENT(TexMgr_Init) EVENT(Draw_Init) EVENT(SCR_Init)
EVENT(R_InitParticleTexture) EVENT(R_InitExtraTextures) EVENT(Sbar_Init) EVENT(IN_ReInit)
EVENT(ClearAllStates) EVENT(CDAudio_Resume) EVENT(BGM_Resume) EVENT(Mod_ReloadTextures)
EVENT(Sky_ContextRestored) EVENT(GL_BuildLightmaps) EVENT(R_BuildWorldVBO) EVENT(R_BuildSkyStencilVBO)
EVENT(Draw_ApplyExternalFonts) EVENT(R_TextEff_Apply)
EVENT(GL_SetupLightmapFmt) EVENT(VID_InitMouseCursors)
#define D_ClearOpenGLTextures(n) printf("clear:%d\n",n)
#define Con_ResetReport(tag) puts("report")
#define W_LoadWadFile(name) puts(name)
#define Draw_CheckStaticSet(s) puts(s)
#define VID_ShiftPalette(p) puts("palette")

static void Cvar_SetValueQuick (cvar_t *, float);
static void Cvar_SetQuick (cvar_t *, const char *);
static void VID_ChangeVideoMode (int);
static void VID_RecalcInterfaceSize (void);
void VID_MenuReset (void);
#ifdef REFERENCE
static int vid_gpu_try, vid_gpu_tried, multisample;
static int vid_menu_fs, vid_menu_fsaa, vid_menunum;
static const char *VID_DriverName (void);
#include "oracle.inc"
#include "display.inc"
#include "recovery.inc"
#include "startup.inc"
#else
static int vid_locked, vid_internal_change, vid_changed;
static SDL_DisplayMode **display_modes;
static vid_window_t video;
static vid_selection_t selection;
static vid_backend_t backend;
#include "live.inc"
static void Boot (void)
{
	vid_options_t options = hw_window_options (com_argc);
	VID_Startup (VID_START, &options);
	VID_Startup (VID_CONFIGURE, &options);
}
static void Configure (void)
{
	vid_options_t options = hw_window_options (com_argc);
	VID_Configure (&options);
}
#define vid_modenum video.current
#define vid_conscale video.scaled
#define vid_adopted_w video.adopted.width
#define vid_adopted_h video.adopted.height
#define WRWidth video.drawable.width
#define WRHeight video.drawable.height
#define vid_default video.fallback
#define vid_usermode video.user
#define vid_maxwidth video.maximum.width
#define vid_maxheight video.maximum.height
#define vid_menu_fs selection.fs
#define vid_menu_fsaa selection.samples
#define vid_menunum selection.mode
#define vid_menu_aspect selection.aspect
#define vid_gpu_try backend.gpu_requested
#define vid_gpu_tried backend.gpu_tried
#define modelist video.modes
#define nummodes (&video.count)
#endif

/* The engine's mirrored mode cvars call back on changes, not on equal sets. */
static void Cvar_SetValueQuick (cvar_t *var, float value)
{
	if (var->value == value) return;
	var->value = value;
	var->integer = (int)value;
	var->name = "mode-cvar";
	var->string = "changed";
	if (var == &vid_fullscreen || var == &vid_config_fscr || var == &vid_desktopfullscreen)
		VID_MirrorFullscreen_f (var);
	else if (var == &vid_mode)
		VID_ModeCvar_f (var);
	else if (var == &vid_width || var == &vid_height || var == &vid_config_glx || var == &vid_config_gly)
	{
		cvar_t *twin = var == &vid_width ? &vid_config_glx : var == &vid_height ? &vid_config_gly :
			var == &vid_config_glx ? &vid_width : &vid_height;
		*twin = *var;
		VID_Changed_f (var);
	}
	else if (var == &vid_refreshrate) VID_Changed_f (var);
}

static void Cvar_SetQuick (cvar_t *var, const char *value)
{
	Cvar_SetValueQuick (var, (float)atoi (value));
}

static void State (void)
{
	printf ("mode=%d/%d user=%d adopted=%dx%d drawable=%dx%d logical=%dx%d "
		"canvas=%dx%d console=%dx%d recalc=%d resized=%d scaled=%d aspect=%.6f "
		"config=%dx%d %d:%d:%d %dHz mode=%d con=%d:%.3f samples=%d "
		"menu=%d:%d:%d:%d pending=%d:%d state=%d:%d:%d:%d\n",
		vid_modenum, *nummodes, vid_usermode, vid_adopted_w, vid_adopted_h,
		WRWidth, WRHeight, lw, lh, vid.width, vid.height, vid.conwidth, vid.conheight,
		vid.recalc_refdef, vid.resized, vid_conscale, VID_PixelAspect (),
		vid_width.integer, vid_height.integer, vid_config_fscr.integer, vid_fullscreen.integer,
		vid_desktopfullscreen.integer, vid_refreshrate.integer, vid_mode.integer,
		vid_config_consize.integer, scr_conscale.value, vid_config_fsaa.integer,
		vid_menunum, vid_menu_aspect, vid_menu_fs, vid_menu_fsaa,
		VID_MenuWindowModePending (), VID_MenuNeedApply (), modestate,
		vid_changed, vid_internal_change, in_mode_set);
}

static void Setup (const char *name, int modes)
{
	memset (&vid, 0, sizeof(vid));
#ifdef REFERENCE
	vid_maxwidth = 640; vid_maxheight = 480;
	vid_default = vid_usermode = vid_modenum = -1; vid_conscale = 0;
#else
	video = (vid_window_t){0};
	backend = (vid_backend_t){.gpu_available = 1};
#ifdef USE_GLES
	backend.gles = 1;
#endif
#ifdef RG_ONLY
	backend.gpu_only = 1;
#endif
#endif
	vid_initialized = in_mode_set = vid_locked = vid_changed = vid_internal_change = 0;
	gpu = vid_gpu_try = vid_gpu_tried = 0;
	vid_gl_refused[0] = 0;
	gl_library = NULL;
	window = &lw; glcontext = &dw;
	modestate = MS_WINDOWED;
	vid_cursors[1] = &dw;
	sdl_has_multisample = 1; gl_max_samples = 8;
	com_argc = 1; driver = name;
	logical_scale = 1; lw = dw = 800; lh = dh = 600;
	WRWidth = vid_adopted_w = lw; WRHeight = vid_adopted_h = lh;
	fs = no_logical = reject = reject_mode = reject_gpu = reject_gl = reject_window = 0;
	reject_load = reject_init = refuse_context = keep = 0;
	exclusive = NULL;
	vid_width = vid_height = vid_mode = vid_config_glx = vid_config_gly = (cvar_t){0};
	vid_config_fscr = vid_fullscreen = vid_config_fsaa = vid_refreshrate = (cvar_t){0};
	vid_desktopfullscreen = (cvar_t){1,1,NULL,NULL};
	vid_config_consize = (cvar_t){640,640,NULL,NULL};
	vid_window_x = vid_window_y = (cvar_t){-1,-1,NULL,NULL};
	vid_vsync = vid_borderless = vid_saveresize = scr_conscale = (cvar_t){0};
	scr_pixelaspect = (cvar_t){1,1,NULL,"1"};
	ndisplays = modes ? 2 : 0;
	count[0] = modes; count[1] = modes > 3 ? 3 : 0;
	for (int i=0; i<modes; ++i) display[0][i] = &advertised[i];
	display[1][0] = &advertised[3]; display[1][1] = &advertised[8]; display[1][2] = &advertised[9];
	VID_PrepareModes ();
	Cvar_SetValueQuick (&vid_mode, vid_default);
	printf ("default=%d max=%dx%d\n", vid_default, vid_maxwidth, vid_maxheight);
	for (int i=0; i<*nummodes; ++i) printf ("%dx%d ", modelist[i].width, modelist[i].height);
	puts ("");
	vid_modenum = vid_default;
	VID_MenuInit ();
}

static void SetMode (void)
{
	if (!setjmp (failure)) VID_SetMode (vid_mode.integer);
	State ();
}

static void Start (void)
{
	if (!setjmp (failure)) Configure ();
	State ();
}

static void Modes (void)
{
	Setup ("offscreen", 0);
	Cvar_SetValueQuick (&vid_width, 8192); Cvar_SetValueQuick (&vid_height, 8192);
	Start ();
	Cvar_SetValueQuick (&vid_config_fscr, 1); SetMode ();
	Setup ("x11", 0);
	Cvar_SetValueQuick (&vid_width, 641); Start ();
	Cvar_SetValueQuick (&vid_desktopfullscreen, 0);
	Cvar_SetValueQuick (&vid_config_fscr, 2); Start ();
	Setup ("x11", 0);
	com_argv[1] = "-force"; com_argc = 2;
	VID_PrepareModes ();
	Cvar_SetValueQuick (&vid_width, 8193); Start ();
	Setup (NULL, 2);
	Setup ("wayland", 150);
	for (int i=0; i<8; ++i)
	{
		Cvar_SetValueQuick (&vid_width, 321+i); Cvar_SetValueQuick (&vid_height, 200+i);
		Start ();
	}
	Setup ("windows", 8);
	com_argv[1] = "-window"; com_argv[2] = "-borderless"; com_argv[3] = "-f";
	com_argv[4] = "-width"; com_argv[5] = "800"; com_argv[6] = "-height";
	com_argv[7] = "600"; com_argv[8] = "-conwidth"; com_argv[9] = "560";
	com_argv[10] = "-fsaa"; com_argv[11] = "8";
	for (int i=1; i<=12; ++i)
	{
		com_argc = i;
		Cvar_SetValueQuick (&vid_config_glx, 640); Cvar_SetValueQuick (&vid_config_gly, 480);
		Start ();
	}
	Cvar_SetValueQuick (&vid_desktopfullscreen, 0);
	Cvar_SetValueQuick (&vid_config_fscr, 2);
	for (int i=0; i<6; ++i)
	{
		float rates[] = {0,60,75,90,144,59.94f};
		vid_refreshrate.value = rates[i];
		SetMode ();
	}
	reject_mode = 1; SetMode ();
	reject = 1; SetMode ();
	reject = reject_mode = 0;
	Cvar_SetValueQuick (&vid_config_fscr, 0);
	vid_window_x.integer = 100; vid_window_y.integer = 32; vid_borderless.integer = 1;
	logical_scale = 2; SetMode ();
	VID_ChangeConsize (-1); State ();
	VID_ChangeConsize (1); State ();
	vid_initialized = 1;
	VID_AutoConScale (); State ();
	vid_config_consize.integer = 0;
	for (int i=0; i<4; ++i)
	{
		const char *ratios[] = {"5:6", "9:0", "1:8", "4"};
		scr_pixelaspect.string = ratios[i]; scr_pixelaspect.value = (float)atoi (ratios[i]);
		scr_conscale.value = (float)i;
		VID_RecalcInterfaceSize (); VID_ConWidth (vid_modenum); State ();
	}
	for (int i=0; i<8; ++i)
	{
		VID_MenuAdjustAspect (1);
		VID_MenuAdjustResolution (-1); State ();
		VID_MenuAdjustResolution (1); State ();
		VID_MenuAdjustMultisample (i < 4 ? 1 : -1);
		VID_MenuAdjustVSync (i < 4 ? 1 : -1);
	}
}

static void Drag (int width, int height)
{
	dw = width; dh = height;
	vid.resized = 1; vid.recalc_refdef = 0;
	VID_AdoptResize ();
	State ();
}

static void Resizes (void)
{
	for (int save=0; save<=1; ++save)
	{
		Setup ("wayland", 8);
		vid_initialized = 1; vid_changed = 0;
		vid_saveresize.integer = save;
		vid_conscale = 1;
		WRWidth = 2113; WRHeight = 1320;
		Drag (2113,1320); Drag (0,0);
		window = NULL; Drag (1920,1200); window = &lw;
		int old = vid_modenum;
		vid_modenum = -1; Drag (1920,1200); vid_modenum = old;
		in_mode_set = 1; Drag (1920,1200); in_mode_set = 0;
		fs = 1; Drag (1920,1200); Drag (1920,1199);
		fs = 0; Drag (1920,1199);
		lw = 1000; lh = 700; Drag (2000,1400);
		vid_internal_change = 1; Drag (1000,700); vid_internal_change = 0;
		no_logical = 1; Drag (800,600); no_logical = 0;
		lw = 0; Drag (999,700);
		VID_SyncCvars (); State ();
#ifdef __EMSCRIPTEN__
		Hexenwail_ResizeCanvas (0,700); State ();
		Hexenwail_ResizeCanvas (777,555); State ();
#endif
	}
	for (int initial=0; initial<3; ++initial)
	for (int live=0; live<=1; ++live)
	for (int preference=0; preference<=1; ++preference)
	for (int dir=-1; dir<=1; dir+=2)
	{
		Setup ("wayland", 8);
		Cvar_SetValueQuick (&vid_config_fscr, initial);
		vid_desktopfullscreen.integer = preference;
		fs = live; lw = 900; lh = 700;
		VID_MenuInit (); vid_changed = 0;
		for (int j=0; j<3; ++j) { VID_MenuAdjustWindowMode (dir); State (); }
		reject = 1; VID_MenuAdjustWindowMode (dir); State ();
		reject = 0; fs = !live; Drag (dw,dh);
		VID_ToggleFullscreen (); State ();
		VID_ToggleFullscreen (); State ();
	}
}

static void Restart (void)
{
	if (!setjmp (failure)) VID_Restart_f ();
	State ();
}

static void Startup (void)
{
	if (!setjmp (failure)) Boot ();
	State ();
}

static void Recovery (void)
{
	for (int i=0; i<8; ++i)
	{
		Setup ("x11", 8);
		com_argv[1] = "-g"; com_argv[2] = "short";
		com_argv[3] = "-gllibrary"; com_argv[4] = "long";
		com_argv[5] = "--gllibrary"; com_argv[6] = "override";
		com_argc = i == 0 ? 1 : (i == 7 ? 7 : i);
		already_initialized = i == 2;
		reject_init = i == 1;
		reject_load = i == 0 || i == 3;
		vid_gpu_try = i == 6;
		Startup ();
	}
	for (int i=0; i<11; ++i)
	{
		Setup ("windows", 8);
		vid_gpu_try = i == 1 || i == 2 || i == 8;
		reject_window = i == 0;
		reject_gpu = i == 1 || i == 3 || i == 8;
		reject_gl = i == 3 || i == 4;
		refuse_context = i >= 5 && i != 8;
		vid_initialized = i == 6; vid_gpu_tried = i == 7; reject_load = i == 8;
		if (i == 9) gl_library = "custom";
#ifndef REFERENCE
		backend.named_library = gl_library != NULL;
#endif
		SetMode ();
	}
	for (int i=0; i<2; ++i)
	{
		Setup ("x11", 8);
		gpu = i; cl.worldmodel = i ? NULL : &cl; vid_initialized = 1;
		vid_changed = 0; VID_Test_f ();
		vid_locked = 1; Restart (); VID_Test_f (); vid_locked = 0;
		Cvar_SetValueQuick (&vid_config_fscr, 1); Restart ();
		Cvar_SetValueQuick (&vid_config_fscr, 0); Restart ();
		Cvar_SetValueQuick (&vid_width, 20000); Restart ();
		Cvar_SetValueQuick (&vid_width, 913); Restart ();
		Cvar_SetValueQuick (&vid_width, 1099); VID_Test_f (); State ();
		keep = 1; Cvar_SetValueQuick (&vid_width, 1200); VID_Test_f (); State ();
		VID_MenuInit (); VID_MenuAdjustResolution (-1); VID_MenuApply (); State ();
		VID_Shutdown ();
	}
	Setup ("x11", 8); reject_init = 1; Restart ();
	Setup ("x11", 8); reject_load = 1; Restart ();
	Setup ("x11", 8); window = NULL; glcontext = NULL; VID_Shutdown ();
}

int main (void)
{
	SDL_DisplayMode modes[] = {
		{1920,1080,60}, {320,199,60}, {640,480,60}, {800,600,120},
		{800,600,90}, {800,600,59.94f}, {320,200,60}, {1024,768,75},
		{1024,768,60}, {1280,1024,90}
	};
	memcpy (advertised, modes, sizeof(modes));
	for (int i=10; i<160; ++i) advertised[i] = (SDL_DisplayMode){1920 + i,1080,60};
	Modes ();
	Resizes ();
	Recovery ();
	return 0;
}
