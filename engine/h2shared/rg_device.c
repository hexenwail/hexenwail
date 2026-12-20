/* rg_device.c -- SDL_GPU backend: device, swapchain and frame (#340 P0, P1c)
 *
 * Under -gpu the window is claimed by an SDL_GPU device instead of a GL
 * context.  The GL renderer still runs, but every GL entry point it calls is
 * a counting no-op (rg_null.c); the seams the renderer draws through
 * (gl_texcreate.c, gl_texbind.c, gl_pipeline.c, gl_uniforms.c, gl_vbo.c,
 * gl_buffer.c, R_Program_Create) have SDL_GPU arms that reach the rest of the backend
 * instead (rg_internal.h has the map).  P1c draws the 2D: console, menus,
 * HUD, loading plaque.  `gpu_unrouted` reports what still reaches the null
 * table, and which routed requests the backend could not do yet.
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef USE_SDL_GPU
#error rg_device.c is the SDL_GPU backend; CMake compiles it only with USE_SDL_GPU
#endif

#include "quakedef.h"
#include "cfgfile.h"
#include "rg_internal.h"
#include "gl_postprocess.h"	/* OIT_GpuStatus (#340 P6e) */
#include <SDL3/SDL_vulkan.h>	/* RG_VulkanMax2D's instance (#340 P5f) */
#include <stddef.h>		/* offsetof */

qboolean	rg_active = false;

SDL_GPUDevice		*rg_dev;
SDL_Window		*rg_win;
/* -gpuheadless (#340 P5f, test-only): the device renders without claiming
 * the window, and the present blits into a stand-in texture instead of a
 * swapchain.  For timing a GPU with no display to present to (the build
 * box's Tesla P4: SDL's offscreen video driver has no Vulkan surface there),
 * as GL's offscreen EGL path does.  Not in any menu, not a cvar. */
qboolean		rg_headless;
/* The Vulkan device's maxImageDimension2D, 0 until asked or when the asking
 * failed (RG_VulkanMax2D, #340 P5f). */
static int		rg_vk_max2d;
/* The depth formats it filters linearly, a bit per RGV_DEPTH_FORMATS entry,
 * asked the same way (#340 P6b). */
static Uint32		rg_vk_depth_linear;
/* The colour formats it blends into, a bit per RGV_BLEND_FORMATS entry
 * (#340 P6c). */
static Uint32		rg_vk_blend;
/* RG_MaxSamples' answer, -1 until the device is asked (#340 P6d) */
static int		rg_max_samples = -1;
static int		RG_VulkanMax2D (const char *name, Uint32 *depth_linear, Uint32 *blend);
/* The device was made with Vulkan's largePoints on, so gl_PointSize 2 is
 * in spec there; off, the square particles are quads (RG_PointsUnsized). */
static qboolean		rg_vk_large_points;
static int		RG_VulkanLargePointsAll (void);
static SDL_GPUPresentMode	rg_present_mode = SDL_GPU_PRESENTMODE_VSYNC;
static float		rg_clear[3] = { 0.25f, 0.5f, 0.75f };
/* r_renderer auto decided this run's start (RG_AutoRun), and why
 * RG_CreateDevice last refused a device, for renderer_status (#103). */
static qboolean		rg_auto_decided;
static char		rg_refused[512];

/* #77 requires a hardware device: a software Vulkan driver would "work" at a
 * frame rate nobody can play at, and a player whose GPU driver is broken is
 * better served by the GL path than by lavapipe.  CI has no GPU, so tests and
 * headless runs turn this on to reach lavapipe.  Test-only: not archived, not
 * in any menu. */
static cvar_t	gpu_allow_software = {"gpu_allow_software", "0", CVAR_NONE};
/* SDL_GPU debug mode (Vulkan validation layers when installed).  Also on
 * whenever `developer` is. */
static cvar_t	gpu_debug = {"gpu_debug", "0", CVAR_NONE};
/* The colour P0 clears the swapchain to: "r g b", 0..1.  Distinctive on
 * purpose, so a frame grab shows at once whether SDL_GPU presented it. */
static cvar_t	gpu_clearcolor = {"gpu_clearcolor", "0.25 0.5 0.75", CVAR_NONE};
/* How many sampler and view descriptors one command buffer may bind before
 * it is submitted and a new one taken (RG_DescriptorCaps, #617).  0: what the
 * driver needs, which only D3D12 has; N > 0: at most N of each on every
 * driver (never above D3D12's heaps), so the split path can be exercised
 * under Vulkan; -1: never split, as before #617.  Test-only: not archived, not in any menu. */
static cvar_t	gpu_descbudget = {"gpu_descbudget", "0", CVAR_NONE};
/* gpu_fault_inject N: the next N frames' swapchain acquire and submits
 * report failure, to drive the device-failure path on a healthy device
 * (RGF_FrameHealth): under 30 (RGF_FAIL_FRAMES) the frames are skipped and
 * the run recovers, at or above it the run ends as on a lost device.  A
 * trigger, reading 0 again once taken.  Test-only: not archived, not in any
 * menu. */
static cvar_t	gpu_fault_inject = {"gpu_fault_inject", "0", CVAR_NONE};

static void RG_ClearColor_f (cvar_t *var)
{
	float	c[3];

	if (sscanf (var->string, "%f %f %f", &c[0], &c[1], &c[2]) != 3)
	{
		Con_Printf ("gpu_clearcolor: want \"r g b\" in 0..1, got \"%s\"\n", var->string);
		return;
	}
	rg_clear[0] = CLAMP (0.0f, c[0], 1.0f);
	rg_clear[1] = CLAMP (0.0f, c[1], 1.0f);
	rg_clear[2] = CLAMP (0.0f, c[2], 1.0f);
}

float *RG_ClearColor (void)
{
	return rg_clear;
}

static void RG_FaultInject_f (cvar_t *var)
{
	if (var->integer <= 0)
		return;
	RG_Frame_FaultInject (var->integer);
	Cvar_SetQuick (var, "0");
}

static const char *RG_RendererDriver (void);
#ifndef RG_ONLY
static qboolean RG_RendererAuto (void);
#endif

/* RGF_FrameHealth: `frames` frames failed in a row, the first with `err`.
 * SDL_GPU and GL cannot trade places in a running process (decision 5 in
 * docs/SDL_GPU_PLAN.md: the GL entry points are rg_null.c's for its life),
 * so the run ends: Sys_Error shuts the host down, config saved, and exits
 * non-zero, saying how to start on GL. */
void RG_DeviceFailed (int frames, const char *err)
{
	Con_Printf ("SDL_GPU: %s failed %d frames in a row (%s)\n", RG_DriverName (), frames, err);
#ifdef RG_ONLY
	Sys_Error ("SDL_GPU (%s) failed: %s; this build has no other renderer", RG_DriverName (), err);
#else
	/* the saved r_renderer starts SDL_GPU too, so dropping -gpu alone is not enough */
	if (COM_CheckParm ("-gpu") && (RG_RendererDriver () || RG_RendererAuto ()))
		Sys_Error ("-gpu failed: %s; run without -gpu and with +r_renderer opengl", err);
	if (COM_CheckParm ("-gpu"))
		Sys_Error ("-gpu failed: %s; run without -gpu", err);
	/* auto would pick the same device again on the next start */
	if (rg_auto_decided)
		Sys_Error ("the %s renderer (r_renderer auto) failed: %s; start with +r_renderer opengl",
			   RG_DriverName (), err);
	Sys_Error ("the %s renderer failed: %s; start with +r_renderer opengl", RG_DriverName (), err);
#endif
}

/* ------------------------------------------------------------------ */
/* Requests a seam routed but the backend cannot do yet                */
/* ------------------------------------------------------------------ */

#define RG_MAX_UNHANDLED	64
static struct {
	const char	*what;		/* a string literal at the call site */
	unsigned long	calls;
} rg_unhandled[RG_MAX_UNHANDLED];
static int		rg_numunhandled;

unsigned long	rg_unhandled_calls;

void RG_NoteUnhandled (const char *what)
{
	int	i;

	rg_unhandled_calls++;
	for (i = 0; i < rg_numunhandled; i++)
	{
		if (rg_unhandled[i].what == what || !strcmp (rg_unhandled[i].what, what))
		{
			rg_unhandled[i].calls++;
			return;
		}
	}
	if (rg_numunhandled == RG_MAX_UNHANDLED)
		i = RG_MAX_UNHANDLED - 1;	/* the last row absorbs the overflow */
	else
	{
		i = rg_numunhandled++;
		rg_unhandled[i].what = what;
		if (developer.integer)
			Con_DPrintf ("SDL_GPU: not handled yet: %s\n", what);
	}
	rg_unhandled[i].calls++;
}

unsigned long RG_UnhandledTotal (int *kinds)
{
	unsigned long	n = 0;
	int		i, k = 0;

	for (i = 0; i < rg_numunhandled; i++)
	{
		n += rg_unhandled[i].calls;
		k += (rg_unhandled[i].calls != 0);
	}
	if (kinds)
		*kinds = k;
	return n;
}

void RG_UnhandledReport (void)
{
	int		i, k;
	unsigned long	n = RG_UnhandledTotal (&k);

	for (i = 0; i < rg_numunhandled; i++)
	{
		if (rg_unhandled[i].calls)
			Con_Printf ("%10lu  (routed, not handled) %s\n", rg_unhandled[i].calls,
				    rg_unhandled[i].what);
	}
	Con_Printf ("gpu_unrouted: %lu routed calls the SDL_GPU backend did not handle, %d kinds\n",
		    n, k);
}

void RG_UnhandledReset (void)
{
	int	i;

	for (i = 0; i < rg_numunhandled; i++)
		rg_unhandled[i].calls = 0;
}

/* gpu_unrouted [reset]: the null table's report, then the backend's. */
static void RG_Unrouted_f (void)
{
	RG_NullGL_Report_f ();
	if (!R_GPU ())
		return;
	if (Cmd_Argc () > 1 && !q_strcasecmp (Cmd_Argv (1), "reset"))
		RG_UnhandledReset ();
	else
		RG_UnhandledReport ();
}

/* r_renderer names one of SDL_GPU's drivers (GitHub #103), or NULL. */
static const char *RG_RendererDriver (void)
{
	const char	*r = Cvar_VariableString ("r_renderer");

	if (!strcmp (r, "vulkan") || !strcmp (r, "direct3d12") || !strcmp (r, "metal"))
		return r;
	return NULL;
}

/* r_renderer auto (GitHub #103): SDL_GPU where RG_AutoProbe says this
 * device meets what the engine draws with on GL, OpenGL everywhere else.
 * Opt-in: the default stays "opengl".  Unused under RG_ONLY. */
#ifndef RG_ONLY
static qboolean RG_RendererAuto (void)
{
	return !strcmp (Cvar_VariableString ("r_renderer"), "auto");
}
#endif

/* auto decides this run: never under -gpu (an explicit ask, with its own
 * driver policy), and never under RG_ONLY, which has no GL to fall back to. */
static qboolean RG_AutoRun (void)
{
#ifdef RG_ONLY
	return false;
#else
	return RG_RendererAuto () && !COM_CheckParm ("-gpu");
#endif
}

qboolean RG_Requested (void)
{
#ifdef RG_ONLY
	/* macOS: SDL_GPU (Metal) is the only renderer, asked for or not */
	return true;
#else
	/* -gpu, the Rendering menu's choice of an SDL_GPU driver, or auto (#103) */
	return COM_CheckParm ("-gpu") != 0 || RG_RendererDriver () != NULL || RG_RendererAuto ();
#endif
}

/* r_renderer is a choice about this machine's GPU and drivers, not about the
 * mod being played, so it is kept in one file at the root of the user
 * directory, shared by every gamedir: <userdir>/renderer.cfg.  config.cfg is
 * per gamedir, and while it was the only home, Vulkan picked while playing a
 * mod (-game sot) was saved to sot/config.cfg alone, and the next start of the
 * base game read data1/config.cfg and came up on OpenGL again.
 *
 * The file wins over the gamedir's config.cfg; the command line wins over
 * both.  r_renderer stays archived, so each config.cfg still carries a copy,
 * but every copy is ignored while the shared file names a renderer, and
 * RG_Init keeps the cvar locked through the startup exec of config.cfg so a
 * stale copy cannot move it (VID_Lock does the same across a game switch). */
#define RG_RENDERER_FILE	"renderer.cfg"

/* The quoted value of an `r_renderer "<name>"` line, as Cvar_WriteVariables
 * writes it, or NULL.  Strict on purpose: anything else in the file is
 * ignored rather than guessed at. */
static const char *RG_ParseRendererLine (char *line)
{
	char	*p = line, *end;

	while (*p == ' ' || *p == '\t')
		p++;
	if (strncmp (p, "r_renderer", 10) || (p[10] != ' ' && p[10] != '\t'))
		return NULL;
	p += 10;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p++ != '\"')
		return NULL;
	end = strchr (p, '\"');
	if (!end || end == p)
		return NULL;
	*end = '\0';
	return p;
}

/* The shared choice, copied into buf; false when the file is missing or
 * names nothing. */
static qboolean RG_ReadSharedRenderer (char *buf, size_t size)
{
	char		path[MAX_OSPATH], line[256];
	const char	*value;
	FILE		*f;
	int		err = 0;
	qboolean	found = false;

	FS_MakePath_BUF (FS_USERBASE, &err, path, sizeof(path), RG_RENDERER_FILE);
	if (err || !(f = Sys_fopen (path, "r")))
		return false;
	while (fgets (line, sizeof(line), f))
	{
		value = RG_ParseRendererLine (line);
		if (value)
		{
			q_strlcpy (buf, value, size);
			found = true;
		}
	}
	fclose (f);
	return found;
}

/* Through a temporary and a rename, as Host_WriteConfiguration does, so the
 * file is only ever old or new, never truncated. */
static void RG_WriteSharedRenderer (const char *value)
{
	char	path[MAX_OSPATH], temppath[MAX_OSPATH];
	FILE	*f;
	int	err = 0, err2 = 0;

	FS_MakePath_BUF (FS_USERBASE, &err, path, sizeof(path), RG_RENDERER_FILE);
	FS_MakePath_BUF (FS_USERBASE, &err2, temppath, sizeof(temppath), RG_RENDERER_FILE ".tmp");
	if (err || err2 || !(f = Sys_fopen (temppath, "w")))
	{
		Con_Printf ("Couldn't write %s\n", RG_RENDERER_FILE);
		return;
	}
	fprintf (f, "// The renderer every game and mod starts with; the Rendering menu writes\n"
		    "// this file.  It wins over r_renderer in any config.cfg.\n"
		    "r_renderer \"%s\"\n", value);
	err = ferror (f);
	if (fclose (f) != 0)
		err = 1;
	if (err || Sys_rename (temppath, path) != 0)
	{
		Con_Printf ("Couldn't write %s\n", RG_RENDERER_FILE);
		Sys_unlink (temppath);
	}
}

/* Any change once startup is done -- the Rendering menu, the console -- is
 * saved for every gamedir at once.  The startup reads happen before this is
 * installed, and a locked cvar refuses the set before the callback runs. */
static void RG_Renderer_f (cvar_t *var)
{
	char	saved[64];

	if (RG_ReadSharedRenderer (saved, sizeof(saved)) && !strcmp (saved, var->string))
		return;
	RG_WriteSharedRenderer (var->string);
}

void RG_Init (void)
{
	/* VID_Init runs before the command line's +commands are executed, and
	 * the device is created inside it, so +gpu_allow_software 1 has to be
	 * read now, the way snd_dma.c reads its early cvars. */
	const char	*early[] = { "gpu_allow_software", "gpu_debug", "gpu_clearcolor" };
	/* r_renderer decides whether SDL_GPU starts at all (RG_Requested), so it
	 * is read from config.cfg now, before VID_Init's own early read (#103) */
	const char	*renderer[] = { "r_renderer" };

	Cvar_RegisterVariable (&gpu_allow_software);
	Cvar_RegisterVariable (&gpu_debug);
	Cvar_RegisterVariable (&gpu_clearcolor);
	Cvar_RegisterVariable (&gpu_descbudget);
	Cvar_RegisterVariable (&gpu_fault_inject);
	Cvar_SetCallback (&gpu_clearcolor, RG_ClearColor_f);
	Cvar_SetCallback (&gpu_fault_inject, RG_FaultInject_f);
	CFG_ReadCvarOverrides (early, (int)(sizeof(early) / sizeof(early[0])));
	CFG_ReadCvars (renderer, 1);
	{
		char		shared[64];
		qboolean	have = RG_ReadSharedRenderer (shared, sizeof(shared));
		cvar_t		*var = Cvar_FindVar ("r_renderer");

		/* the shared file over this gamedir's config.cfg (see above) */
		if (have)
			Cvar_Set ("r_renderer", shared);
		CFG_ReadCvarOverrides (renderer, 1);
		/* Save what this start settled on whenever it differs from the file:
		 * the first start after upgrading moves a choice that only lived in
		 * this gamedir's config.cfg into the shared file, and a
		 * +r_renderer on the command line sticks, as it did when config.cfg
		 * archived it.  A missing file at the default stays missing. */
		if (var && (have ? strcmp (shared, var->string)
				 : strcmp (var->string, var->default_string)))
			RG_WriteSharedRenderer (var->string);
		/* Hold it through the startup exec of config.cfg, whose own copy may
		 * be stale; Host_Init's Cvar_UnlockAll releases it afterwards. */
		Cvar_LockVar ("r_renderer");
		if (var)
			Cvar_SetCallback (var, RG_Renderer_f);
	}
	RG_ClearColor_f (&gpu_clearcolor);

	Cmd_AddCommand ("gpu_unrouted", RG_Unrouted_f);
	Cmd_AddCommand ("gpu_frametimes", RG_FrameTimes_f);
}

static const char *RG_PresentModeName (SDL_GPUPresentMode mode)
{
	switch (mode)
	{
	case SDL_GPU_PRESENTMODE_VSYNC:		return "vsync";
	case SDL_GPU_PRESENTMODE_IMMEDIATE:	return "immediate";
	case SDL_GPU_PRESENTMODE_MAILBOX:	return "mailbox";
	}
	return "?";
}

/* vid_vsync: 0 off, 1 on, -1 adaptive.  SDL_GPU has no adaptive mode;
 * mailbox is the nearest (no tearing, no blocking), and VSYNC is the one
 * mode SDL guarantees, so every request falls back to it. */
static SDL_GPUPresentMode RG_PickPresentMode (int vsync)
{
	SDL_GPUPresentMode	want[2];
	int			i, n = 0;

	if (vsync == 0)
	{
		want[n++] = SDL_GPU_PRESENTMODE_IMMEDIATE;
		want[n++] = SDL_GPU_PRESENTMODE_MAILBOX;
	}
	else if (vsync < 0)
		want[n++] = SDL_GPU_PRESENTMODE_MAILBOX;
	for (i = 0; i < n; i++)
	{
		if (SDL_WindowSupportsGPUPresentMode (rg_dev, rg_win, want[i]))
			return want[i];
	}
	return SDL_GPU_PRESENTMODE_VSYNC;
}

/* VkPhysicalDeviceFeatures: 55 VkBool32s in a fixed order since Vulkan 1.0
 * (vulkan_core.h), largePoints the 17th.  Spelled here for the reason
 * rgvkprops_t is: the build has no Vulkan headers. */
#define RGV_NUM_FEATURES	55
#define RGV_FEAT_LARGE_POINTS	16
#define RGV_API_1_0		0x00400000u	/* VK_MAKE_API_VERSION of 0, 1, 0, 0 */

static SDL_GPUDevice *RG_TryDeviceWith (const char *driver, qboolean debug, qboolean software, qboolean large_points)
{
	SDL_PropertiesID	props;
	SDL_GPUShaderFormat	fmts = RG_EmbeddedFormats ();
	SDL_GPUDevice		*dev;
	SDL_GPUVulkanOptions	vkopts;
	Uint32			vkfeat[RGV_NUM_FEATURES];

	props = SDL_CreateProperties ();
	if (large_points)
	{
		/* At API 1.0 with no extensions, SDL's only change for options is
		 * OR-ing these features into its own and refusing a physical
		 * device without them (SDL 3.4, VULKAN_INTERNAL_AddOptInVulkanOptions). */
		SDL_zero (vkopts);
		SDL_zeroa (vkfeat);
		vkfeat[RGV_FEAT_LARGE_POINTS] = 1;
		vkopts.vulkan_api_version = RGV_API_1_0;
		vkopts.vulkan_10_physical_device_features = vkfeat;
		SDL_SetPointerProperty (props, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER, &vkopts);
	}
	/* What the binary carries (#340 P7b): SPIR-V everywhere, and DXIL /
	 * MSL where the platform has D3D12 / Metal.  SDL picks only a driver
	 * whose format is offered. */
	SDL_SetBooleanProperty (props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
	SDL_SetBooleanProperty (props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXIL_BOOLEAN,
				(fmts & SDL_GPU_SHADERFORMAT_DXIL) != 0);
	SDL_SetBooleanProperty (props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN,
				(fmts & SDL_GPU_SHADERFORMAT_MSL) != 0);
	SDL_SetBooleanProperty (props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, debug);
	SDL_SetBooleanProperty (props, SDL_PROP_GPU_DEVICE_CREATE_PREFERLOWPOWER_BOOLEAN, false);
	SDL_SetBooleanProperty (props,
		SDL_PROP_GPU_DEVICE_CREATE_VULKAN_REQUIRE_HARDWARE_ACCELERATION_BOOLEAN, !software);
	if (driver)
		SDL_SetStringProperty (props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, driver);
	dev = SDL_CreateGPUDeviceWithProperties (props);
	SDL_DestroyProperties (props);
	return dev;
}

/* One device, on driver `driver` (NULL: SDL's choice among those the
 * embedded formats allow, or the SDL_GPU_DRIVER hint's).
 *
 * On Vulkan the square particles' gl_PointSize 2 needs the largePoints
 * feature, which SDL enables only when asked.  It is asked for only when
 * every physical device has it: SDL refuses a device without a requested
 * feature, so asking where one GPU lacks it could move the run onto
 * another GPU, a far worse trade than drawing quads.  Not asked, or the
 * device not made with it, the squares are quads (RG_PointsUnsized), as on
 * D3D12.  -gpunolargepoints forces that, to sweep the quads on Vulkan. */
static SDL_GPUDevice *RG_TryDevice (const char *driver, qboolean debug, qboolean software)
{
	SDL_GPUDevice	*dev;

	rg_vk_large_points = false;
	if (driver && !SDL_strcasecmp (driver, "vulkan") && !COM_CheckParm ("-gpunolargepoints") &&
	    RG_VulkanLargePointsAll () == 1)
	{
		dev = RG_TryDeviceWith (driver, debug, software, true);
		if (dev)
		{
			rg_vk_large_points = true;
			return dev;
		}
		Con_SafePrintf ("SDL_GPU: a Vulkan device with largePoints failed (%s); retrying without\n",
				SDL_GetError ());
	}
	return RG_TryDeviceWith (driver, debug, software, false);
}

qboolean RG_VulkanLargePoints (void)
{
	return rg_vk_large_points;
}

/* The driver nobody asked to change: Vulkan, every phase's, except on
 * macOS, which has Metal alone (RG_ONLY; MoltenVK is not shipped). */
#ifdef __APPLE__
#define RG_DEFAULT_DRIVER	"metal"
#else
#define RG_DEFAULT_DRIVER	"vulkan"
#endif

/* What RG_AutoProbe asks of the device, for renderer_status. */
#define RG_AUTO_CHECKS	"device limits read, textures to 16384, a sampled depth-stencil format, D16 shadow " \
			"maps filtered, blending into RGBA16F/R32F/RGBA32F, the compute storage formats, 4x MSAA"

/* The formats the GPU features ask R_StorageFormatOk for, as they ask. */
static const struct {
	GLenum		fmt, target, access;
	const char	*what;
} rg_auto_storage[] = {
	{ GL_R32F,	GL_TEXTURE_2D,	GL_WRITE_ONLY,	"R32F storage (Hi-Z)" },
	{ GL_RGBA32UI,	GL_TEXTURE_3D,	GL_WRITE_ONLY,	"RGBA32UI 3D storage (light grid)" },
	{ GL_RG16F,	GL_TEXTURE_2D,	GL_READ_WRITE,	"RG16F storage (SSAO)" },
	{ GL_R8,	GL_TEXTURE_2D,	GL_WRITE_ONLY,	"R8 storage (SSAO)" },
	{ GL_R32UI,	GL_TEXTURE_2D,	GL_READ_WRITE,	"R32UI storage (SSAO)" },
	{ GL_RGBA8,	GL_TEXTURE_3D,	GL_WRITE_ONLY,	"RGBA8 3D storage (post-process LUT)" },
};

/* The float targets HDR, bloom and OIT render and blend into. */
static const struct {
	SDL_GPUTextureFormat	fmt;
	const char		*what;
} rg_auto_blend[] = {
	{ SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,	"RGBA16F (HDR, bloom)" },
	{ SDL_GPU_TEXTUREFORMAT_R32_FLOAT,		"R32F (OIT moments)" },
	{ SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT,	"RGBA32F (OIT moments)" },
};

static void RG_AutoMiss (char *why, size_t n, const char *what)
{
	size_t	len = strlen (why);

	if (len + 1 < n)
		q_snprintf (why + len, n - len, "%s%s", len ? "; " : "", what);
}

/* r_renderer auto's probe (GitHub #103): does the device RG_CreateDevice
 * just made give the engine what a GL 4.3 context guarantees it, so that
 * SDL_GPU draws everything GL would?  Asked of that device, not a throwaway
 * one.  Not asked, because SDL makes no device without them: anisotropy
 * (RG_MaxAnisotropy), storage buffers, compute.  Not required: Vulkan's
 * largePoints, without which the square particles are the two-pixel quads
 * D3D12 draws (#606).  `why` gets every miss, "; "-joined; true for none. */
static qboolean RG_AutoProbe (char *why, size_t n)
{
	SDL_GPUTextureFormat	depth = SDL_GPU_TEXTUREFORMAT_INVALID;
	char			buf[96];
	size_t			i;

	why[0] = 0;
	/* -gpudriver or SDL_GPU_DRIVER can name another driver, which this
	 * probe cannot ask the limits of and which auto does not start */
	if (strcmp (RG_DriverName (), "vulkan"))
	{
		q_snprintf (buf, sizeof(buf), "auto starts Vulkan alone, and %s was named", RG_DriverName ());
		RG_AutoMiss (why, n, buf);
	}
	/* unread, the engine runs on the spec's floors and assumes the rest */
	else if (rg_vk_max2d <= 0 || !RG_FormatBlendsAsked () || !RG_DepthFiltersAsked ())
		RG_AutoMiss (why, n, "the Vulkan device's limits could not be read");
	/* GL 4.3's GL_MAX_TEXTURE_SIZE floor: below it big maps lose the lightmap atlas */
	if (RG_MaxTextureSize () < 16384)
	{
		q_snprintf (buf, sizeof(buf), "textures only to %d, GL guarantees 16384", RG_MaxTextureSize ());
		RG_AutoMiss (why, n, buf);
	}
	if (SDL_GPUTextureSupportsFormat (rg_dev, SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT, SDL_GPU_TEXTURETYPE_2D,
					  SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER))
		depth = SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT;
	else if (SDL_GPUTextureSupportsFormat (rg_dev, SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT,
					       SDL_GPU_TEXTURETYPE_2D,
					       SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET |
					       SDL_GPU_TEXTUREUSAGE_SAMPLER))
		depth = SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT;
	else
		RG_AutoMiss (why, n, "no depth-stencil format it can sample (post-process depth, the sky's stencil)");
	/* the dynamic lights' shadow maps are D16 (gl_shadow.c) */
	if (!RG_DepthFiltersLinear (SDL_GPU_TEXTUREFORMAT_D16_UNORM))
		RG_AutoMiss (why, n, "D16 depth not filtered linearly (shadow maps)");
	for (i = 0; i < sizeof(rg_auto_blend) / sizeof(rg_auto_blend[0]); i++)
	{
		if (!SDL_GPUTextureSupportsFormat (rg_dev, rg_auto_blend[i].fmt, SDL_GPU_TEXTURETYPE_2D,
						   SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER) ||
		    !RG_FormatBlends (rg_auto_blend[i].fmt))
		{
			q_snprintf (buf, sizeof(buf), "no blended %s target", rg_auto_blend[i].what);
			RG_AutoMiss (why, n, buf);
		}
	}
	for (i = 0; i < sizeof(rg_auto_storage) / sizeof(rg_auto_storage[0]); i++)
	{
		if (!RG_StorageFormatOk (rg_auto_storage[i].fmt, rg_auto_storage[i].target, rg_auto_storage[i].access))
		{
			q_snprintf (buf, sizeof(buf), "no %s", rg_auto_storage[i].what);
			RG_AutoMiss (why, n, buf);
		}
	}
	/* GL 4.3's GL_MAX_SAMPLES floor, for the MSAA scene's formats */
	if (!SDL_GPUTextureSupportsSampleCount (rg_dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_SAMPLECOUNT_4) ||
	    !SDL_GPUTextureSupportsSampleCount (rg_dev, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, SDL_GPU_SAMPLECOUNT_4) ||
	    (depth != SDL_GPU_TEXTUREFORMAT_INVALID &&
	     !SDL_GPUTextureSupportsSampleCount (rg_dev, depth, SDL_GPU_SAMPLECOUNT_4)))
		RG_AutoMiss (why, n, "no 4x MSAA for the scene's formats");
	return why[0] == 0;
}

qboolean RG_AutoDecided (void)
{
	return rg_auto_decided;
}

/* renderer_status, on either backend: how a start that tried SDL_GPU went. */
void RG_StartStatus (void)
{
	if (rg_auto_decided && rg_active)
		Con_Printf ("[RENDERER] r_renderer auto: SDL_GPU on %s; the device passed the probe (%s)\n",
			    RG_DriverName (), RG_AUTO_CHECKS);
	else if (rg_auto_decided)
		Con_Printf ("[RENDERER] r_renderer auto: OpenGL, because %s\n",
			    rg_refused[0] ? rg_refused : "SDL_GPU did not start");
	else if (!rg_active && rg_refused[0])
		Con_Printf ("[RENDERER] SDL_GPU was asked for and did not start (%s); drawing with OpenGL\n",
			    rg_refused);
}

qboolean RG_CreateDevice (SDL_Window *window, int vsync)
{
	qboolean		debug, software;
	const char		*name, *driver = NULL;
	char			miss[384];
	int			i;

	debug = gpu_debug.integer || developer.integer || COM_CheckParm ("-developer");
	software = gpu_allow_software.integer != 0;
	rg_auto_decided = RG_AutoRun ();
	rg_refused[0] = 0;

	/* Which driver (#340 P7b).  Explicit is honoured or refused, never
	 * swapped: a run that asked for D3D12 and got Vulkan would test the
	 * wrong thing.  Explicit is -gpudriver <name> (vulkan, direct3d12,
	 * metal) or SDL's SDL_GPU_DRIVER hint.  SDL reads the hint itself and
	 * ranks it above the name property, so the two disagreeing is refused
	 * here rather than let the hint win silently.
	 *
	 * Asked for neither, the client starts on Vulkan, the driver every
	 * phase was verified on (SDL alone would put D3D12 and Metal first).
	 * Where Vulkan cannot start and the binary carries DXIL (Windows), it
	 * tries D3D12 next: since P7c the world and models draw there too
	 * (16 scenes against Vulkan under Wine + vkd3d, 48-80 dB; square
	 * particles are quads there, D3D12 having no point size, #606).
	 * Only then does the caller fall back to GL.  r_renderer auto tries
	 * Vulkan alone: D3D12 has run under Wine only, never on a native
	 * driver (docs/SDL_GPU_PLAN.md, Open), and GL draws everything it would
	 * (#103). */
	{
		const char	*hint = SDL_GetHint (SDL_HINT_GPU_DRIVER);

		i = COM_CheckParm ("-gpudriver");
		if (i && i + 1 < com_argc)
			driver = com_argv[i + 1];
		if (driver && hint && *hint && SDL_strcasecmp (driver, hint))
		{
			Con_SafePrintf ("SDL_GPU: -gpudriver %s and SDL_GPU_DRIVER=%s disagree; refusing "
					"rather than let SDL take the hint\n", driver, hint);
			q_snprintf (rg_refused, sizeof(rg_refused), "-gpudriver %s and SDL_GPU_DRIVER=%s disagree",
				    driver, hint);
			return false;
		}
		if (!driver && hint && *hint)
			driver = hint;
		/* the Rendering menu's choice: asked for, so honoured or refused */
		if (!driver)
			driver = RG_RendererDriver ();
		rg_dev = RG_TryDevice (driver ? driver : RG_DEFAULT_DRIVER, debug, software);
		if (!rg_dev && !driver && !rg_auto_decided && (RG_EmbeddedFormats () & SDL_GPU_SHADERFORMAT_DXIL))
		{
			/* the fallback, never a swap: nothing was asked for */
			Con_SafePrintf ("SDL_GPU: no Vulkan device (%s); trying Direct3D 12\n", SDL_GetError ());
			rg_dev = RG_TryDevice ("direct3d12", debug, software);
			if (rg_dev)
				driver = "direct3d12";
		}
		if (rg_dev && driver && SDL_strcasecmp (SDL_GetGPUDeviceDriver (rg_dev), driver))
		{
			/* SDL names its drivers as asked; anything else is a swap. */
			Con_SafePrintf ("SDL_GPU: asked for %s, SDL started %s; refusing\n", driver,
					SDL_GetGPUDeviceDriver (rg_dev));
			q_snprintf (rg_refused, sizeof(rg_refused), "asked for %s, SDL started %s", driver,
				    SDL_GetGPUDeviceDriver (rg_dev));
			SDL_DestroyGPUDevice (rg_dev);
			rg_dev = NULL;
			return false;
		}
		if (!rg_dev)
		{
			q_snprintf (rg_refused, sizeof(rg_refused), "no device on %s (%s)%s",
				    driver ? driver : ((!rg_auto_decided && (RG_EmbeddedFormats () & SDL_GPU_SHADERFORMAT_DXIL)) ?
						       RG_DEFAULT_DRIVER " or direct3d12" : RG_DEFAULT_DRIVER),
				    SDL_GetError (),
				    software ? "" : "; software drivers are refused unless gpu_allow_software is 1");
			Con_SafePrintf ("SDL_GPU: %s\n", rg_refused);
			return false;
		}
	}
	rg_headless = COM_CheckParm ("-gpuheadless") != 0;
	if (!rg_headless && !SDL_ClaimWindowForGPUDevice (rg_dev, window))
	{
		q_snprintf (rg_refused, sizeof(rg_refused), "cannot claim the window (%s)", SDL_GetError ());
		Con_SafePrintf ("SDL_GPU: %s\n", rg_refused);
		SDL_DestroyGPUDevice (rg_dev);
		rg_dev = NULL;
		return false;
	}
	rg_win = window;

	/* No program can be built without the blobs (rg_shader.c has where
	 * they are looked for), and a device that can only clear is no use to
	 * a player: refuse, and the caller falls back to GL. */
	RG_Shader_Init ();
	if (!RG_ShaderSource ())
	{
		/* rg_shader.c has said which source lacked what. */
		q_snprintf (rg_refused, sizeof(rg_refused), "no shaders %s can take", RG_DriverName ());
		Con_SafePrintf ("SDL_GPU: %s\n", rg_refused);
		if (!rg_headless)
			SDL_ReleaseWindowFromGPUDevice (rg_dev, window);
		SDL_DestroyGPUDevice (rg_dev);
		rg_dev = NULL;
		rg_win = NULL;
		rg_headless = false;
		return false;
	}
	RG_SetVSync (vsync);

	name = SDL_GetStringProperty (SDL_GetGPUDeviceProperties (rg_dev),
				      SDL_PROP_GPU_DEVICE_NAME_STRING, "unknown device");
	rg_vk_depth_linear = rg_vk_blend = 0;
	rg_vk_max2d = !strcmp (RG_DriverName (), "vulkan")
		? RG_VulkanMax2D (name, &rg_vk_depth_linear, &rg_vk_blend) : 0;
	/* auto's probe, on this device and before anything is built on it:
	 * a miss still leaves the window to the GL fallback (#103) */
	if (rg_auto_decided && !RG_AutoProbe (miss, sizeof(miss)))
	{
		q_snprintf (rg_refused, sizeof(rg_refused), "%s on %s misses: %s", RG_DriverName (), name, miss);
		Con_SafePrintf ("SDL_GPU: r_renderer auto: %s\n", rg_refused);
		if (!rg_headless)
			SDL_ReleaseWindowFromGPUDevice (rg_dev, window);
		SDL_DestroyGPUDevice (rg_dev);
		rg_dev = NULL;
		rg_win = NULL;
		rg_headless = false;
		rg_vk_max2d = 0;
		rg_vk_depth_linear = rg_vk_blend = 0;
		return false;
	}
	if (rg_auto_decided)
		Con_SafePrintf ("SDL_GPU: r_renderer auto: %s on %s passed the probe\n", RG_DriverName (), name);
	Con_SafePrintf ("SDL_GPU: %s on %s, present %s, debug %s%s, shaders from %s, textures to %d\n",
			RG_DriverName (), name, rg_headless ? "headless" : RG_PresentModeName (rg_present_mode),
			debug ? "on" : "off", software ? ", software drivers allowed" : "",
			RG_ShaderSource (), RG_MaxTextureSize ());
	rg_active = true;
	RG_Res_Init ();
	RG_Buf_Init ();
	RG_Pipeline_Init ();
	/* after RG_Pipeline_Init, which decides it */
	Con_SafePrintf ("SDL_GPU: square particles as %s\n", RG_PointsModeName ());
	RG_Frame_Init ();
	RG_Target_Init ();
	return true;
}

/* VID_ApplyVSync's arm: the menu and vid_vsync change the present mode live,
 * as SDL_GL_SetSwapInterval does on the GL path. */
void RG_SetVSync (int vsync)
{
	if (!rg_dev || !rg_win || rg_headless)
		return;
	rg_present_mode = RG_PickPresentMode (vsync);
	if (!SDL_SetGPUSwapchainParameters (rg_dev, rg_win,
					    SDL_GPU_SWAPCHAINCOMPOSITION_SDR, rg_present_mode))
	{
		Con_SafePrintf ("SDL_GPU: present mode %s refused (%s), using vsync\n",
				RG_PresentModeName (rg_present_mode), SDL_GetError ());
		rg_present_mode = SDL_GPU_PRESENTMODE_VSYNC;
		SDL_SetGPUSwapchainParameters (rg_dev, rg_win,
					       SDL_GPU_SWAPCHAINCOMPOSITION_SDR, rg_present_mode);
	}
}

void RG_Shutdown (void)
{
	if (!rg_dev)
		return;
	SDL_WaitForGPUIdle (rg_dev);
	RG_Frame_Shutdown ();
	RG_Target_Shutdown ();
	RG_Pipeline_Shutdown ();
	RG_Shader_Shutdown ();
	RG_Res_Shutdown ();
	RG_Buf_Shutdown ();
	if (rg_win && !rg_headless)
		SDL_ReleaseWindowFromGPUDevice (rg_dev, rg_win);
	SDL_DestroyGPUDevice (rg_dev);
	rg_dev = NULL;
	rg_win = NULL;
	rg_headless = false;
	rg_vk_max2d = 0;
	rg_vk_depth_linear = rg_vk_blend = 0;
	rg_max_samples = -1;
	rg_active = false;
}

const char *RG_DriverName (void)
{
	const char	*d = rg_dev ? SDL_GetGPUDeviceDriver (rg_dev) : NULL;

	return d ? d : "none";
}

void RG_GetDriverInfo (const char **vendor, const char **device, const char **version)
{
	SDL_PropertiesID props = SDL_GetGPUDeviceProperties (rg_dev);

	*vendor = SDL_GetStringProperty (props, SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING, "(unknown)");
	*device = SDL_GetStringProperty (props, SDL_PROP_GPU_DEVICE_NAME_STRING, "(unknown)");
	/* The free-form DRIVER_INFO property can contain a multiline build log. */
	*version = SDL_GetStringProperty (props, SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING, "(unknown)");
}

/* SDL 3.4 has no query for a device's texture limit (SDL_GetGPUDeviceProperties
 * carries names and versions only), so this is the floor each backend's
 * requirements guarantee, never more than the 16384 SDL_CreateGPUTexture's
 * debug-mode validation allows (SDL_gpu.c MAX_2D_DIMENSION):
 *   direct3d12  16384  D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION; SDL requires
 *                      feature level 11_0 (SDL_gpu.h "System Requirements")
 *   metal       16384  Apple's feature set tables, for the Mac2 and A9
 *                      (Apple3) families SDL requires
 *   vulkan       4096  maxImageDimension2D's required minimum (Vulkan spec,
 *                      "Required Limits"); SDL checks no limit when it picks
 *                      a physical device, so a 4096 part is accepted
 * An unknown driver gets the smallest of them.  Vulkan, the only driver
 * RG_CreateDevice can get while it offers SPIR-V alone, asks the device
 * itself (rg_vk_max2d, #340 P5f): at the floor a map past 120 lightmap pages
 * (15 rows of 8 at 260 px, gl_rsurf.c) lost the atlas and with it GPU
 * lightstyles and the GPU world cull, where GL on the same box kept them --
 * Storm over Thyrion's courtyard has 189. */
int RG_MaxTextureSize (void)
{
	const char	*d = RG_DriverName ();

	if (!strcmp (d, "direct3d12") || !strcmp (d, "metal"))
		return 16384;
	if (!strcmp (d, "vulkan") && rg_vk_max2d >= 4096)
		return rg_vk_max2d < 16384 ? rg_vk_max2d : 16384;
	return 4096;
}

/* SDL 3.4 has no anisotropy query either, and none is needed: 16 is the
 * limit on every backend for every device SDL will create.
 *   vulkan      SDL requests samplerAnisotropy (FEATURE_ANISOTROPY defaults
 *               to true and RG_TryDeviceWith never clears it) and rejects a
 *               physical device without it; the spec's "Required Limits"
 *               make maxSamplerAnisotropy at least 16 on any device with the
 *               feature.  SDL passes max_anisotropy to vkCreateSampler
 *               unclamped, so above the device limit would be a validation
 *               error: 16 is never above it.
 *   direct3d12  D3D12_REQ_MAXANISOTROPY, 16 on every feature level.
 *   metal       MTLSamplerDescriptor.maxAnisotropy accepts 1 to 16.
 * No desktop GPU reports more than 16 through GL either. */
float RG_MaxAnisotropy (void)
{
	return 16.0f;
}

/* SDL's D3D12 driver ORs D3D12_ANISOTROPIC_FILTERING_BIT into the basic
 * filter it encodes, so point min or mag filtering (gl_texturemode's
 * GL_NEAREST_*) makes an undefined D3D12_FILTER, and point mip filtering
 * one that needs an optional cap (AnisoFilterWithPointMipSupported).
 * Vulkan and Metal take anisotropy with any filter, as GL does. */
qboolean RG_AnisotropyNeedsTrilinear (void)
{
	return !strcmp (RG_DriverName (), "direct3d12");
}

/* SDL 3.4.12's D3D12 driver gives each command buffer one shader-visible
 * sampler heap of 2048 descriptors and one view heap of 65536
 * (SAMPLER_GPU_DESCRIPTOR_COUNT, VIEW_GPU_DESCRIPTOR_COUNT in
 * SDL_gpu_d3d12.c), and copies a draw's descriptors into them with no check
 * that the run fits: D3D12_INTERNAL_WriteGPUDescriptors takes fresh heaps
 * only when the index is already at the end, so a 3-sampler bind at index
 * 2047 writes two descriptors past the heap.  Under vkd3d that reads what
 * follows the heap as a descriptor: #617's crash on courtyard's 6,000-draw
 * frame.  On a native driver it is the same out-of-bounds write.  Even a
 * clean swap is wrong, since SetDescriptorHeaps strands every table set into
 * the old heaps that the draw does not rebind.  So a command buffer is kept
 * under both and SDL never reaches its swap (rg_frame.c RGF_DescFits).
 * Vulkan allocates descriptor sets from pools that grow: no cap. */
#define RG_D3D12_SAMPLER_HEAP	2048
#define RG_D3D12_VIEW_HEAP	65536

void RG_DescriptorCaps (Uint32 *samplers, Uint32 *views)
{
	int	b = gpu_descbudget.integer;

	*samplers = *views = 0;
	if (b < 0)
		return;
	if (!strcmp (RG_DriverName (), "direct3d12"))
	{
		*samplers = RG_D3D12_SAMPLER_HEAP;
		*views = RG_D3D12_VIEW_HEAP;
	}
	/* N lowers a driver's cap, never lifts it past the heap */
	if (b > 0)
	{
		*samplers = *samplers ? q_min (*samplers, (Uint32) b) : (Uint32) b;
		*views = *views ? q_min (*views, (Uint32) b) : (Uint32) b;
	}
}

SDL_GPUSampleCount RG_SampleCount (int samples)
{
	switch (samples)
	{
	case 2:	return SDL_GPU_SAMPLECOUNT_2;
	case 4:	return SDL_GPU_SAMPLECOUNT_4;
	case 8:	return SDL_GPU_SAMPLECOUNT_8;
	}
	return SDL_GPU_SAMPLECOUNT_1;
}

/* What the MSAA scene is built from (gl_postprocess.c PP_CreateFBO): its
 * colour renderbuffer, RGBA8 or (r_hdr) RGBA16F, and its DEPTH24_STENCIL8,
 * which is the scene's own depth format (RG_Frame_DepthFormat).  A count
 * any of the three lacks is no count the scene can have. */
static const struct {
	GLenum		gl;
	const char	*name;
} RGV_MSAA_FORMATS[] = {
	{ GL_RGBA8,		"RGBA8" },
	{ GL_RGBA16F,		"RGBA16F" },
	{ GL_DEPTH24_STENCIL8,	"depth" },
};
static int	rg_msaa_counts[3];	/* per RGV_MSAA_FORMATS entry, a bit per 2/4/8 */
static int	rg_msaa_rounded;	/* scene counts rounded up (RG_SceneSamples) */

static const int	rg_msaa_steps[] = { 2, 4, 8 };
#define RG_NUM_MSAA_STEPS	(int)(sizeof(rg_msaa_steps) / sizeof(rg_msaa_steps[0]))

/* The counts every scene format offers, a bit per rg_msaa_steps entry. */
static int RG_MsaaCommon (void)
{
	return rg_msaa_counts[0] & rg_msaa_counts[1] & rg_msaa_counts[2];
}

int RG_MaxSamples (void)
{
	const int	*counts = rg_msaa_steps;
	int		i, k;

	if (!rg_dev)
		return 0;
	if (rg_max_samples >= 0)
		return rg_max_samples;
	rg_max_samples = 0;
	for (i = 0; i < (int)(sizeof(RGV_MSAA_FORMATS) / sizeof(RGV_MSAA_FORMATS[0])); i++)
	{
		rg_msaa_counts[i] = 0;
		for (k = 0; k < RG_NUM_MSAA_STEPS; k++)
		{
			if (RG_SupportedSamples (RGV_MSAA_FORMATS[i].gl, counts[k]) == counts[k])
				rg_msaa_counts[i] |= 1 << k;
		}
	}
	/* GL_MAX_SAMPLES is a bound, not a set: the largest count every scene
	 * format has.  One the device skips below it (2x where only 4x and 8x
	 * exist) rounds up, as glRenderbufferStorageMultisample's does. */
	for (k = RG_NUM_MSAA_STEPS - 1; k >= 0 && !rg_max_samples; k--)
	{
		if (RG_MsaaCommon () & (1 << k))
			rg_max_samples = counts[k];
	}
	return rg_max_samples;
}

int RG_SceneSamples (int want)
{
	static int	said;
	int		k;

	if (want <= 1 || RG_MaxSamples () <= 0)
		return 0;
	for (k = 0; k < RG_NUM_MSAA_STEPS; k++)
	{
		if (rg_msaa_steps[k] >= want && (RG_MsaaCommon () & (1 << k)))
		{
			/* Said once per count asked: PP_SceneSamples is called
			 * every frame (PP_NeedsPostProcess, gl_lodbias auto). */
			if (rg_msaa_steps[k] != want && said != want)
			{
				said = want;
				rg_msaa_rounded++;
				Con_SafePrintf ("SDL_GPU: %dx MSAA is not offered for every scene format; %dx "
						"instead, as GL rounds up\n", want, rg_msaa_steps[k]);
			}
			return rg_msaa_steps[k];
		}
	}
	return 0;
}

static void RG_MsaaStatus (void)
{
	int	i;

	if (rg_max_samples < 0)
		return;
	Con_Printf ("[RENDERER] SDL_GPU MSAA: up to %dx (gl_max_samples); sample counts offered:",
		    rg_max_samples);
	for (i = 0; i < (int)(sizeof(RGV_MSAA_FORMATS) / sizeof(RGV_MSAA_FORMATS[0])); i++)
		Con_Printf ("%s %s%s%s%s", i ? "," : "", RGV_MSAA_FORMATS[i].name,
			    (rg_msaa_counts[i] & 1) ? " 2" : "", (rg_msaa_counts[i] & 2) ? " 4" : "",
			    (rg_msaa_counts[i] & 4) ? " 8" : "");
	Con_Printf ("; %d scene counts rounded up; no sample-rate shading (vid_fsaamode does nothing)\n",
		    rg_msaa_rounded);
}

/* The head of VkPhysicalDeviceProperties, through limits.maxImageDimension2D
 * and on to the first VkDeviceSize, which gives the limits their 8-byte
 * alignment.  Vulkan's ABI has been fixed since 1.0 (vulkan_core.h); spelled
 * here because the build has SDL_vulkan.h's handles and no Vulkan headers. */
typedef struct {
	Uint32	api_version, driver_version, vendor_id, device_id, device_type;
	char	device_name[256];	/* VK_MAX_PHYSICAL_DEVICE_NAME_SIZE */
	Uint8	cache_uuid[16];		/* VK_UUID_SIZE */
	struct {
		Uint32	max1d, max2d, max3d, maxcube, maxlayers, maxtexelbuf, maxubo, maxssbo,
			maxpush, maxalloc, maxsamplers;
		Uint64	buffer_image_granularity;
	} limits;
} rgvkprops_t;
COMPILE_TIME_ASSERT (rgvkprops_name, offsetof (rgvkprops_t, device_name) == 20);
COMPILE_TIME_ASSERT (rgvkprops_max2d, offsetof (rgvkprops_t, limits.max2d) == 300);

typedef struct {
	int		stype;		/* VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, 1 */
	const void	*next;
	Uint32		flags;
	const void	*app;
	Uint32		nlayers;
	const char	*const *layers;
	Uint32		nexts;
	const char	*const *exts;
} rgvkinstinfo_t;

#if defined(_WIN32) && !defined(_WIN64)
#define RG_VKAPI	__stdcall
#else
#define RG_VKAPI
#endif
typedef void *(RG_VKAPI *rgvk_gipa_t) (void *instance, const char *name);
typedef int (RG_VKAPI *rgvk_create_t) (const rgvkinstinfo_t *info, const void *alloc, void **instance);
typedef void (RG_VKAPI *rgvk_destroy_t) (void *instance, const void *alloc);
typedef int (RG_VKAPI *rgvk_enum_t) (void *instance, Uint32 *count, void **devices);
typedef void (RG_VKAPI *rgvk_props_t) (void *device, void *props);
typedef void (RG_VKAPI *rgvk_feats_t) (void *device, Uint32 *features);	/* VkPhysicalDeviceFeatures */
/* VkExtensionProperties: VK_MAX_EXTENSION_NAME_SIZE chars, then specVersion. */
typedef struct {
	char	name[256];
	Uint32	spec_version;
} rgvkextprops_t;
typedef int (RG_VKAPI *rgvk_extenum_t) (const char *layer, Uint32 *count, rgvkextprops_t *props);
#define RGV_PORTABILITY_EXT		"VK_KHR_portability_enumeration"
#define RGV_ENUMERATE_PORTABILITY	0x00000001u	/* VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR */
/* VkFormatProperties: linear-tiling, optimal-tiling and buffer features. */
typedef struct {
	Uint32	linear, optimal, buffer;
} rgvkfmtprops_t;
typedef void (RG_VKAPI *rgvk_fmtprops_t) (void *device, int format, rgvkfmtprops_t *props);
#define RGV_FILTER_LINEAR	0x00001000u	/* VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT */
#define RGV_BLEND		0x00000100u	/* VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT */
/* rg_vk_depth_linear: the device was asked.  Unasked (a driver other than
 * Vulkan, or the instance failed) is not a "no": the sampler keeps what GL
 * asked for, as before P6b, and renderer_status says it is unknown. */
#define RGV_ASKED		0x80000000u

/* The depth formats SDL_GPU has, and the VkFormat SDL 3.4.12 makes each of
 * (SDL_gpu_vulkan.c SDLToVK_TextureFormat). */
static const struct {
	SDL_GPUTextureFormat	sdl;
	int			vk;
} RGV_DEPTH_FORMATS[] = {
	{ SDL_GPU_TEXTUREFORMAT_D16_UNORM,		124 },	/* VK_FORMAT_D16_UNORM */
	{ SDL_GPU_TEXTUREFORMAT_D24_UNORM,		125 },	/* VK_FORMAT_X8_D24_UNORM_PACK32 */
	{ SDL_GPU_TEXTUREFORMAT_D32_FLOAT,		126 },	/* VK_FORMAT_D32_SFLOAT */
	{ SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT,	129 },	/* VK_FORMAT_D24_UNORM_S8_UINT */
	{ SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT,	130 },	/* VK_FORMAT_D32_SFLOAT_S8_UINT */
};

/* The float colour formats a blended render target here can have.  Vulkan
 * makes blending mandatory for R16G16B16A16_SFLOAT and optional for the
 * 32-bit ones, which MBOIT's moment targets are (#340 P6c). */
static const struct {
	SDL_GPUTextureFormat	sdl;
	int			vk;
} RGV_BLEND_FORMATS[] = {
	{ SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,	97 },	/* VK_FORMAT_R16G16B16A16_SFLOAT */
	{ SDL_GPU_TEXTUREFORMAT_R32_FLOAT,		100 },	/* VK_FORMAT_R32_SFLOAT */
	{ SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT,	109 },	/* VK_FORMAT_R32G32B32A32_SFLOAT */
};

qboolean RG_FormatBlendsAsked (void)
{
	return (rg_vk_blend & RGV_ASKED) != 0;
}

qboolean RG_FormatBlends (SDL_GPUTextureFormat fmt)
{
	size_t	i;

	if (!(rg_vk_blend & RGV_ASKED))
		return true;
	for (i = 0; i < sizeof(RGV_BLEND_FORMATS) / sizeof(RGV_BLEND_FORMATS[0]); i++)
	{
		if (RGV_BLEND_FORMATS[i].sdl == fmt)
			return (rg_vk_blend >> i) & 1;
	}
	return true;	/* blending into the others is mandatory */
}

qboolean RG_DepthFiltersAsked (void)
{
	return (rg_vk_depth_linear & RGV_ASKED) != 0;
}

qboolean RG_DepthFiltersLinear (SDL_GPUTextureFormat fmt)
{
	size_t	i;

	if (!(rg_vk_depth_linear & RGV_ASKED))
		return true;
	for (i = 0; i < sizeof(RGV_DEPTH_FORMATS) / sizeof(RGV_DEPTH_FORMATS[0]); i++)
	{
		if (RGV_DEPTH_FORMATS[i].sdl == fmt)
			return (rg_vk_depth_linear >> i) & 1;
	}
	return false;
}

/* maxImageDimension2D of the physical device SDL_GPU named `name`, from an
 * instance of our own (no layers, no extensions, no surface); 0 when any
 * step fails or no device has that name.  SDL's Vulkan backend names the
 * device with its deviceName, so the two match.  *depth_linear gets the
 * RGV_DEPTH_FORMATS it filters linearly in optimal tiling, the tiling SDL
 * makes every texture in (#340 P6b); 0 when that cannot be asked.  *blend
 * the same for the RGV_BLEND_FORMATS it blends into (#340 P6c). */
static int RG_VulkanMax2D (const char *name, Uint32 *depth_linear, Uint32 *blend)
{
	rgvk_gipa_t	gipa;
	rgvk_create_t	create;
	rgvk_destroy_t	destroy;
	rgvk_enum_t	enumerate;
	rgvk_props_t	props;
	rgvk_fmtprops_t	fmtprops;
	rgvkinstinfo_t	info;
	void		*inst = NULL, *devs[16];
	Uint32		i, n = 16;
	int		found = 0;
	union { rgvkprops_t p; Uint8 bytes[2048]; } pr;	/* the whole struct is 824 bytes */

	if (!name || !SDL_Vulkan_LoadLibrary (NULL))
		return 0;
	gipa = (rgvk_gipa_t) SDL_Vulkan_GetVkGetInstanceProcAddr ();
	create = gipa ? (rgvk_create_t) gipa (NULL, "vkCreateInstance") : NULL;
	SDL_zero (info);
	info.stype = 1;
	if (create && create (&info, NULL, &inst) == 0 && inst)
	{
		destroy = (rgvk_destroy_t) gipa (inst, "vkDestroyInstance");
		enumerate = (rgvk_enum_t) gipa (inst, "vkEnumeratePhysicalDevices");
		props = (rgvk_props_t) gipa (inst, "vkGetPhysicalDeviceProperties");
		fmtprops = (rgvk_fmtprops_t) gipa (inst, "vkGetPhysicalDeviceFormatProperties");
		/* VK_INCOMPLETE (5) still fills the first 16 */
		if (enumerate && props && enumerate (inst, &n, devs) >= 0)
		{
			for (i = 0; i < n && i < 16 && !found; i++)
			{
				memset (&pr, 0, sizeof(pr));
				props (devs[i], &pr);
				pr.p.device_name[sizeof(pr.p.device_name) - 1] = 0;
				if (!strcmp (pr.p.device_name, name))
				{
					size_t	k;

					found = (int) pr.p.limits.max2d;
					for (k = 0; fmtprops && k < sizeof(RGV_DEPTH_FORMATS) / sizeof(RGV_DEPTH_FORMATS[0]); k++)
					{
						rgvkfmtprops_t	fp;

						memset (&fp, 0, sizeof(fp));
						fmtprops (devs[i], RGV_DEPTH_FORMATS[k].vk, &fp);
						if (fp.optimal & RGV_FILTER_LINEAR)
							*depth_linear |= 1u << k;
					}
					for (k = 0; fmtprops && k < sizeof(RGV_BLEND_FORMATS) / sizeof(RGV_BLEND_FORMATS[0]); k++)
					{
						rgvkfmtprops_t	fp;

						memset (&fp, 0, sizeof(fp));
						fmtprops (devs[i], RGV_BLEND_FORMATS[k].vk, &fp);
						if (fp.optimal & RGV_BLEND)
							*blend |= 1u << k;
					}
					if (fmtprops)
					{
						*depth_linear |= RGV_ASKED;
						*blend |= RGV_ASKED;
					}
				}
			}
		}
		if (destroy)
			destroy (inst, NULL);
	}
	SDL_Vulkan_UnloadLibrary ();
	return found;
}

/* 1 when every Vulkan physical device has largePoints, 0 when one lacks it,
 * -1 when it could not be asked (no loader, no instance, no device, or more
 * than 16 devices).  Only 1 makes RG_TryDevice ask SDL for the feature. */
static int RG_VulkanLargePointsAll (void)
{
	rgvk_gipa_t	gipa;
	rgvk_create_t	create;
	rgvk_destroy_t	destroy;
	rgvk_enum_t	enumerate;
	rgvk_feats_t	feats;
	rgvkinstinfo_t	info;
	void		*inst = NULL, *devs[16];
	Uint32		i, n = 16;
	int		all = -1;

	rgvk_extenum_t	extenum;
	static const char *const portability[1] = { RGV_PORTABILITY_EXT };

	if (!SDL_Vulkan_LoadLibrary (NULL))
		return -1;
	gipa = (rgvk_gipa_t) SDL_Vulkan_GetVkGetInstanceProcAddr ();
	create = gipa ? (rgvk_create_t) gipa (NULL, "vkCreateInstance") : NULL;
	extenum = gipa ? (rgvk_extenum_t) gipa (NULL, "vkEnumerateInstanceExtensionProperties") : NULL;
	SDL_zero (info);
	info.stype = 1;
	/* See the devices SDL sees: SDL enables portability enumeration
	 * whenever the loader offers it (VULKAN_INTERNAL_CreateInstance), and
	 * without it a portability-only driver is hidden from this instance. */
	if (extenum)
	{
		Uint32		ne = 0, k;
		rgvkextprops_t	*ep;

		if (extenum (NULL, &ne, NULL) == 0 && ne > 0 &&
		    (ep = (rgvkextprops_t *) SDL_calloc (ne, sizeof(*ep))) != NULL)
		{
			if (extenum (NULL, &ne, ep) >= 0)
			{
				for (k = 0; k < ne; k++)
				{
					ep[k].name[sizeof(ep[k].name) - 1] = 0;
					if (!strcmp (ep[k].name, RGV_PORTABILITY_EXT))
					{
						info.flags = RGV_ENUMERATE_PORTABILITY;
						info.nexts = 1;
						info.exts = portability;
					}
				}
			}
			SDL_free (ep);
		}
	}
	if (create && create (&info, NULL, &inst) == 0 && inst)
	{
		destroy = (rgvk_destroy_t) gipa (inst, "vkDestroyInstance");
		enumerate = (rgvk_enum_t) gipa (inst, "vkEnumeratePhysicalDevices");
		feats = (rgvk_feats_t) gipa (inst, "vkGetPhysicalDeviceFeatures");
		/* VK_SUCCESS only: VK_INCOMPLETE means a device went unseen */
		if (enumerate && feats && enumerate (inst, &n, devs) == 0 && n > 0 && n <= 16)
		{
			all = 1;
			for (i = 0; i < n; i++)
			{
				Uint32	f[RGV_NUM_FEATURES];

				SDL_zeroa (f);
				feats (devs[i], f);
				if (!f[RGV_FEAT_LARGE_POINTS])
					all = 0;
			}
		}
		if (destroy)
			destroy (inst, NULL);
	}
	SDL_Vulkan_UnloadLibrary ();
	return all;
}

void RG_EndFrame (qboolean show)
{
	if (!rg_dev)
		return;
	RG_Frame_End (show);
}

void RG_Status (void)
{
	int		hit;
	unsigned long	total = RG_NullGL_Total (&hit);
	const char	*name = rg_dev ?
		SDL_GetStringProperty (SDL_GetGPUDeviceProperties (rg_dev),
				       SDL_PROP_GPU_DEVICE_NAME_STRING, "unknown device") : "none";

	Con_Printf ("[RENDERER] SDL_GPU driver=%s device=%s present=%s swapchain=%s\n",
		    RG_DriverName (), name, rg_headless ? "headless" : RG_PresentModeName (rg_present_mode),
		    rg_dev && !rg_headless ? "SDR" : "none");
	Con_Printf ("[RENDERER] SDL_GPU P6h: 2D, world, brush and alias models, the stencilled sky, liquids, "
		    "particles, sprites, glows, fog and mirrors drawn, post-process (gamma, contrast, r_scale, FXAA, "
		    "r_softemu on the GPU palette LUT, the underwater warp, motion blur, bloom, HDR) on render "
		    "targets, compute passes and readbacks, clustered dynamic lights and GPU lightstyles, "
		    "the GPU world cull and its indirect draws, the Hi-Z pyramid with no fence wait, SSAO, "
		    "soft particles, the dynamic lights' cube shadow maps, order-independent transparency "
		    "(r_oit 1 and 2, under MSAA too, its targets resolved) on two colour targets, MSAA "
		    "(vid_fsaa 2, 4, 8) through the "
		    "post-process chain with a resolve pass, the world, "
		    "brush models, sky pre-pass and alias meshes from their vertex buffers, instanced and "
		    "skeletal alias models from their storage buffers; GL runs against "
		    "the null table (%lu calls into %d entry points, see gpu_unrouted)\n", total, hit);
	Con_Printf ("[RENDERER] SDL_GPU shaders from %s\n", RG_ShaderSource () ? RG_ShaderSource () : "nowhere");
	if (rg_dev)
	{
		Con_Printf ("[RENDERER] SDL_GPU square particles as %s\n", RG_PointsModeName ());
		RG_Frame_Status ();
		RG_Pipeline_Status ();
		RG_MsaaStatus ();
		OIT_GpuStatus ();
		RG_Target_Status ();
		RG_Res_Status ();
		RG_Buf_Status ();
	}
}
