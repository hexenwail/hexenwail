#!/usr/bin/env python3
"""r_renderer auto: SDL_GPU where the device passes a probe, OpenGL elsewhere (GitHub #103).

`r_renderer auto` is opt-in (the default stays "opengl").  At startup it asks
for an SDL_GPU device on Vulkan the way the Rendering menu's "vulkan" does,
then RG_AutoProbe asks that same device whether it gives the engine what a GL
4.3 context guarantees (textures to 16384, a sampled depth-stencil format,
linear D16 shadow maps, blending into the HDR / OIT float targets, the
compute storage formats the GPU features ask for, 4x MSAA).  A miss refuses
the device and VID_SetMode's existing same-process fallback starts GL;
renderer_status says what auto chose and why.

This lifts the decision code out of engine/h2shared/rg_device.c
(RG_RendererDriver, RG_RendererAuto, RG_AutoRun, RG_Requested,
RG_DeviceFailed, RG_AutoProbe and its tables, RG_StartStatus), compiles it
twice against a fake SDL / engine (desktop, and RG_ONLY for macOS), and
checks:

  * only "auto" starts auto; auto never decides a -gpu run (the explicit ask)
    nor an RG_ONLY one (no GL to fall back to); an explicit driver value is
    not auto;
  * the probe passes a healthy device and names every miss, one axis at a
    time, and several at once; D32S8 stands in for a missing D24S8; the
    Vulkan-only limits check is skipped off Vulkan;
  * a mid-run device failure ends in Sys_Error saying how to start on GL,
    "+r_renderer opengl" whenever auto would pick SDL_GPU again (with -gpu
    too);
  * renderer_status's start line: the driver auto chose, or OpenGL and the
    reason, or why an explicit ask fell back, and nothing for a plain GL run;

and, from the source:

  * RG_CreateDevice records auto's decision and clears the reason before any
    way out, skips the D3D12 fallback under auto, runs the probe after the
    Vulkan limits are read and before rg_active, and every refusal records
    why;
  * the probe's storage table is exactly what the features ask
    R_StorageFormatOk for, so the two cannot drift;
  * the default r_renderer stays "opengl"; renderer_status prints the start
    line on either backend; the software web build answers no for auto;
  * the Rendering menu offers "auto" on the desktop SDL_GPU build alone, and
    every value and note it can draw fits the 320-wide panel (12 columns
    right of x=220, 40 for a note);
  * README, docs/SDL_GPU_PLAN.md and lint.yml carry it.

The checks then run on mutants that must fail (`--no-mutants` skips them).
Stock python3 and a C compiler; lint.yml.
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
DEVICE = "engine/h2shared/rg_device.c"
VIDSDL = "engine/h2shared/gl_vidsdl.c"
SOFTWEB = "engine/h2shared/vid_soft_web.c"
MENU = "engine/hexen2/menu.c"
README = "README.md"
PLAN = "docs/SDL_GPU_PLAN.md"
LINT = ".github/workflows/lint.yml"

PRELUDE = r'''
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <setjmp.h>
typedef int qboolean;
#define true 1
#define false 0
#define q_snprintf snprintf
typedef unsigned int GLenum;
#define GL_TEXTURE_2D	0x0DE1
#define GL_TEXTURE_3D	0x806F
#define GL_WRITE_ONLY	0x88B9
#define GL_READ_WRITE	0x88BA
#define GL_R8		0x8229
#define GL_R32F		0x822E
#define GL_RG16F	0x822F
#define GL_R32UI	0x8236
#define GL_RGBA8	0x8058
#define GL_RGBA32UI	0x8D70
typedef int SDL_GPUTextureFormat;
typedef int SDL_GPUTextureType;
typedef unsigned int SDL_GPUTextureUsageFlags;
typedef int SDL_GPUSampleCount;
typedef struct SDL_GPUDevice SDL_GPUDevice;
enum {
	SDL_GPU_TEXTUREFORMAT_INVALID, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
	SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, SDL_GPU_TEXTUREFORMAT_R32_FLOAT,
	SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT, SDL_GPU_TEXTUREFORMAT_D16_UNORM,
	SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT, SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT, NUM_FMT
};
#define SDL_GPU_TEXTURETYPE_2D			0
#define SDL_GPU_TEXTUREUSAGE_SAMPLER		1u
#define SDL_GPU_TEXTUREUSAGE_COLOR_TARGET	2u
#define SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET 4u
#define SDL_GPU_SAMPLECOUNT_4			4

static SDL_GPUDevice *rg_dev = (SDL_GPUDevice *) 1;
static qboolean rg_active;
static int rg_vk_max2d;

/* the fake world */
static char f_renderer[32] = "opengl";
static int f_gpu_arg;
static const char *f_driver = "vulkan";
static int f_max_tex = 16384, f_asked = 1, f_d16_linear = 1;
static int f_fmt_no[NUM_FMT], f_blend_no[NUM_FMT], f_ms_no[NUM_FMT];
static GLenum f_storage_no;
static int f_storage_asked;
static char f_out[4096], f_err[512];
static jmp_buf f_jmp;
static int failures;
#define CHECK(c, what) do { if (!(c)) { printf ("FAIL line %d: %s\n", __LINE__, what); failures++; } } while (0)

static const char *Cvar_VariableString (const char *name)
{
	return strcmp (name, "r_renderer") ? "" : f_renderer;
}
static int COM_CheckParm (const char *p) { return !strcmp (p, "-gpu") ? f_gpu_arg : 0; }
static void Con_Printf (const char *fmt, ...)
{
	va_list	ap;
	size_t	n = strlen (f_out);

	va_start (ap, fmt);
	vsnprintf (f_out + n, sizeof(f_out) - n, fmt, ap);
	va_end (ap);
}
static void Sys_Error (const char *fmt, ...)
{
	va_list	ap;

	va_start (ap, fmt);
	vsnprintf (f_err, sizeof(f_err), fmt, ap);
	va_end (ap);
	longjmp (f_jmp, 1);
}
static const char *RG_DriverName (void) { return f_driver; }
static int RG_MaxTextureSize (void) { return f_max_tex; }
static qboolean RG_FormatBlendsAsked (void) { return f_asked; }
static qboolean RG_DepthFiltersAsked (void) { return f_asked; }
static qboolean RG_DepthFiltersLinear (SDL_GPUTextureFormat f) { return f == SDL_GPU_TEXTUREFORMAT_D16_UNORM ? f_d16_linear : 1; }
static qboolean RG_FormatBlends (SDL_GPUTextureFormat f) { return !f_blend_no[f]; }
static qboolean SDL_GPUTextureSupportsFormat (SDL_GPUDevice *d, SDL_GPUTextureFormat f, SDL_GPUTextureType t,
					      SDL_GPUTextureUsageFlags u)
{
	(void) d; (void) t; (void) u;
	return !f_fmt_no[f];
}
static qboolean SDL_GPUTextureSupportsSampleCount (SDL_GPUDevice *d, SDL_GPUTextureFormat f, SDL_GPUSampleCount c)
{
	(void) d;
	return c == SDL_GPU_SAMPLECOUNT_4 && !f_ms_no[f];
}
static qboolean RG_StorageFormatOk (GLenum fmt, GLenum target, GLenum access)
{
	(void) target; (void) access;
	f_storage_asked++;
	return fmt != f_storage_no;
}
'''

MAIN = r'''
static void healthy (void)
{
	memset (f_fmt_no, 0, sizeof(f_fmt_no));
	memset (f_blend_no, 0, sizeof(f_blend_no));
	memset (f_ms_no, 0, sizeof(f_ms_no));
	f_storage_no = 0;
	f_storage_asked = 0;
	f_driver = "vulkan";
	f_max_tex = 16384;
	f_asked = 1;
	f_d16_linear = 1;
	rg_vk_max2d = 16384;
}

static char why[384];

static int probe (void)
{
	return RG_AutoProbe (why, sizeof(why));
}

static const char *failed (int frames, const char *err)
{
	f_err[0] = 0;
	if (!setjmp (f_jmp))
	{
		RG_DeviceFailed (frames, err);
		return "(returned)";
	}
	return f_err;
}

static const char *status (void)
{
	f_out[0] = 0;
	RG_StartStatus ();
	return f_out;
}

int main (void)
{
	const char *m;

#ifdef RG_ONLY
	strcpy (f_renderer, "auto");
	CHECK (RG_Requested (), "RG_ONLY: SDL_GPU is always requested");
	CHECK (!RG_AutoRun (), "RG_ONLY: auto never decides (no GL to fall back to)");
	strcpy (f_renderer, "metal");
	CHECK (!RG_AutoRun (), "RG_ONLY: metal is not auto");
	m = failed (30, "lost");
	CHECK (strstr (m, "no other renderer") != NULL, "RG_ONLY: the failure says there is no other renderer");
#else
	/* who decides */
	strcpy (f_renderer, "opengl"); f_gpu_arg = 0;
	CHECK (!RG_Requested () && !RG_AutoRun (), "opengl, no -gpu: GL, auto out of it");
	strcpy (f_renderer, "auto");
	CHECK (RG_Requested (), "auto asks for SDL_GPU");
	CHECK (RG_AutoRun (), "auto decides a run with no -gpu");
	CHECK (RG_RendererDriver () == NULL, "auto names no driver: the probe decides, not the menu");
	f_gpu_arg = 1;
	CHECK (RG_Requested () && !RG_AutoRun (), "-gpu wins over auto");
	f_gpu_arg = 0;
	strcpy (f_renderer, "vulkan");
	CHECK (RG_Requested () && !RG_AutoRun (), "an explicit driver is not auto");
	strcpy (f_renderer, "Auto");
	CHECK (!RG_AutoRun (), "only the exact value auto");
	strcpy (f_renderer, "");
	CHECK (!RG_Requested () && !RG_AutoRun (), "an empty value is GL");

	/* the probe */
	healthy ();
	CHECK (probe () && why[0] == 0, "a healthy Vulkan device passes the probe");
	CHECK (f_storage_asked == 6, "the probe asks every storage format the features ask");

	healthy (); f_asked = 0;
	CHECK (!probe () && strstr (why, "limits could not be read"), "Vulkan limits unread: refused");
	healthy (); rg_vk_max2d = 0;
	CHECK (!probe () && strstr (why, "limits could not be read"), "Vulkan max2d unread: refused");
	healthy (); f_driver = "direct3d12";
	CHECK (!probe () && strstr (why, "auto starts Vulkan alone, and direct3d12 was named"),
	       "a driver named by -gpudriver or SDL_GPU_DRIVER is not Vulkan: refused");

	healthy (); f_max_tex = 8192;
	CHECK (!probe () && strstr (why, "textures only to 8192"), "8192 textures: refused, GL guarantees 16384");

	healthy (); f_fmt_no[SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT] = 1;
	CHECK (probe (), "D32S8 stands in for a missing D24S8");
	f_fmt_no[SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT] = 1;
	CHECK (!probe () && strstr (why, "depth-stencil"), "no sampled depth-stencil: refused");

	healthy (); f_d16_linear = 0;
	CHECK (!probe () && strstr (why, "D16"), "D16 not filtered linearly: refused");

	healthy (); f_fmt_no[SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT] = 1;
	CHECK (!probe () && strstr (why, "RGBA16F"), "no RGBA16F target: refused");
	healthy (); f_blend_no[SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT] = 1;
	CHECK (!probe () && strstr (why, "RGBA16F"), "RGBA16F not blended: refused");
	healthy (); f_blend_no[SDL_GPU_TEXTUREFORMAT_R32_FLOAT] = 1;
	CHECK (!probe () && strstr (why, "R32F (OIT"), "R32F not blended: refused");
	healthy (); f_blend_no[SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT] = 1;
	CHECK (!probe () && strstr (why, "RGBA32F"), "RGBA32F not blended: refused");

	{
		static const struct { GLenum f; const char *w; } st[] = {
			{ GL_R32F, "R32F storage" }, { GL_RGBA32UI, "RGBA32UI 3D" }, { GL_RG16F, "RG16F" },
			{ GL_R8, "R8 storage" }, { GL_R32UI, "R32UI" }, { GL_RGBA8, "RGBA8 3D" },
		};
		size_t	i;

		for (i = 0; i < sizeof(st) / sizeof(st[0]); i++)
		{
			healthy (); f_storage_no = st[i].f;
			CHECK (!probe () && strstr (why, st[i].w), st[i].w);
		}
	}

	healthy (); f_ms_no[SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM] = 1;
	CHECK (!probe () && strstr (why, "4x MSAA"), "no 4x MSAA on RGBA8: refused");
	healthy (); f_ms_no[SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT] = 1;
	CHECK (!probe () && strstr (why, "4x MSAA"), "no 4x MSAA on RGBA16F: refused");
	healthy (); f_ms_no[SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT] = 1;
	CHECK (!probe () && strstr (why, "4x MSAA"), "no 4x MSAA on the scene depth: refused");

	healthy (); f_max_tex = 4096; f_d16_linear = 0;
	CHECK (!probe () && strstr (why, "textures only to 4096") && strstr (why, "; D16"),
	       "every miss is named, \"; \"-joined");

	/* mid-run failure: always the way to start on GL */
	strcpy (f_renderer, "auto"); f_gpu_arg = 0; f_driver = "vulkan"; rg_auto_decided = true;
	m = failed (30, "device lost");
	CHECK (strstr (m, "+r_renderer opengl") && strstr (m, "auto") && strstr (m, "device lost"),
	       "auto: the failure says to start with +r_renderer opengl");
	f_gpu_arg = 1;
	m = failed (30, "device lost");
	CHECK (strstr (m, "run without -gpu and with +r_renderer opengl") != NULL,
	       "-gpu over a saved auto: dropping -gpu alone would start SDL_GPU again");
	strcpy (f_renderer, "opengl"); rg_auto_decided = false;
	m = failed (30, "device lost");
	CHECK (strstr (m, "run without -gpu") && !strstr (m, "r_renderer"), "-gpu over opengl: run without -gpu");
	f_gpu_arg = 0; strcpy (f_renderer, "vulkan");
	m = failed (30, "device lost");
	CHECK (strstr (m, "start with +r_renderer opengl") != NULL, "the menu's vulkan: +r_renderer opengl");
	strcpy (f_renderer, "auto");
	m = failed (30, "device lost");
	CHECK (strstr (m, "start with +r_renderer opengl") && !strstr (m, "(r_renderer auto)"),
	       "auto picked in the menu after a vulkan start: the message names the start, not the menu");

	/* renderer_status */
	rg_auto_decided = true; rg_active = true; rg_refused[0] = 0; f_driver = "vulkan";
	m = status ();
	CHECK (strstr (m, "r_renderer auto: SDL_GPU on vulkan") != NULL, "auto's choice of SDL_GPU is said");
	rg_active = false; f_driver = "none";
	snprintf (rg_refused, sizeof(rg_refused), "vulkan on X misses: no 4x MSAA for the scene's formats");
	m = status ();
	CHECK (strstr (m, "r_renderer auto: OpenGL, because vulkan on X misses: no 4x MSAA") != NULL,
	       "auto's fall back to GL says why");
	rg_auto_decided = false;
	snprintf (rg_refused, sizeof(rg_refused), "no device on vulkan (none)");
	m = status ();
	CHECK (strstr (m, "asked for and did not start (no device on vulkan (none))") != NULL,
	       "an explicit ask that fell back says why");
	rg_refused[0] = 0;
	m = status ();
	CHECK (m[0] == 0, "a plain GL run prints no start line");
#endif

	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


def function(text, head_rx, what):
    m = re.search(head_rx, text, flags=re.M)
    if not m:
        raise AssertionError("cannot find " + what)
    brace = m.end() - 1 if m.group(0).endswith("{") else text.index("{", m.end())
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[m.start():end]


def squash(s):
    return re.sub(r"\s+", "", s)


def strip_c_comments(s):
    return re.sub(r"/\*.*?\*/", " ", s, flags=re.S)


def lift(device):
    """The decision code, in definition order, ready for the fakes."""
    parts = []
    m = re.search(r"^#define RG_AUTO_CHECKS[^\n]*(?:\\\n[^\n]*)*", device, flags=re.M)
    if not m:
        raise AssertionError("cannot find RG_AUTO_CHECKS")
    parts.append(m.group(0))
    parts.append("static qboolean rg_auto_decided;\nstatic char rg_refused[512];")
    for name in ("rg_auto_storage", "rg_auto_blend"):
        m = re.search(r"^static const struct \{[^}]*\} %s\[\] = \{.*?\n\};" % name, device, flags=re.M | re.S)
        if not m:
            raise AssertionError("cannot find " + name)
        parts.append(m.group(0))
    for name, rx in (
            ("RG_RendererDriver", r"^static const char \*RG_RendererDriver \(void\)\n\{"),
            ("RG_RendererAuto", r"^static qboolean RG_RendererAuto \(void\)\n\{"),
            ("RG_AutoRun", r"^static qboolean RG_AutoRun \(void\)\n\{"),
            ("RG_Requested", r"^qboolean RG_Requested \(void\)\n\{"),
            ("RG_DeviceFailed", r"^void RG_DeviceFailed \("),
            ("RG_AutoMiss", r"^static void RG_AutoMiss \("),
            ("RG_AutoProbe", r"^static qboolean RG_AutoProbe \("),
            ("RG_StartStatus", r"^void RG_StartStatus \(void\)\n\{")):
        parts.append(function(device, rx, name))
    return "\n\n".join(parts)


def compiler():
    for cc in (os.environ.get("CC"), "cc", "gcc", "clang"):
        if cc and shutil.which(cc):
            return cc
    return None


def behaviour(device, cc):
    errs = []
    try:
        src = PRELUDE + lift(device) + MAIN
    except AssertionError as e:
        return [str(e)]
    with tempfile.TemporaryDirectory() as d:
        c = Path(d) / "auto.c"
        c.write_text(src)
        for defs in ([], ["-DRG_ONLY"]):
            exe = Path(d) / ("auto" + ("_only" if defs else ""))
            r = subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-Wno-unused-function",
                                "-Wno-unused-variable", "-Wno-unused-but-set-variable"] + defs +
                               ["-o", str(exe), str(c)], capture_output=True, text=True)
            if r.returncode:
                errs.append("the lifted decision code does not compile%s:\n%s" %
                            (" under RG_ONLY" if defs else "", r.stderr[-1500:]))
                continue
            r = subprocess.run([str(exe)], capture_output=True, text=True)
            if r.returncode or r.stdout.strip() != "ok":
                errs.append("behaviour%s:\n%s" % (" under RG_ONLY" if defs else "", r.stdout.strip()))
    return errs


def storage_calls(root, texts):
    """Every literal R_StorageFormatOk (fmt, target, access) call outside its definition."""
    calls = set()
    for p in sorted((root / "engine/h2shared").glob("*.c")):
        rel = "engine/h2shared/" + p.name
        t = strip_c_comments(texts.get(rel) or p.read_text(errors="replace"))
        for m in re.finditer(r"\bR_StorageFormatOk\s*\(\s*(GL_\w+)\s*,\s*(GL_\w+)\s*,\s*(GL_\w+)\s*\)", t):
            calls.add(m.groups())
    return calls


def source_checks(root, t):
    errs = []
    dev = t[DEVICE]
    cd = squash(strip_c_comments(function(dev, r"^qboolean RG_CreateDevice \(", "RG_CreateDevice")))

    # auto's decision and the reason are set before any way out
    head = "rg_auto_decided=RG_AutoRun();rg_refused[0]=0;"
    hp, fr = cd.find(head), cd.find("returnfalse;")
    if hp < 0 or (0 <= fr < hp):
        errs.append("RG_CreateDevice must set rg_auto_decided = RG_AutoRun () and clear rg_refused before its "
                    "first way out")
    if "if(!rg_dev&&!driver&&!rg_auto_decided&&(RG_EmbeddedFormats()&SDL_GPU_SHADERFORMAT_DXIL))" not in cd:
        errs.append("RG_CreateDevice: auto must not take the D3D12 fallback (unverified on native drivers)")
    vk = cd.find("RG_VulkanMax2D(name,&rg_vk_depth_linear,&rg_vk_blend)")
    pr = cd.find("if(rg_auto_decided&&!RG_AutoProbe(miss,sizeof(miss))){")
    act = cd.find("rg_active=true;")
    if not (0 <= vk < pr < act):
        errs.append("RG_CreateDevice must run RG_AutoProbe under auto after the Vulkan limits are read and "
                    "before rg_active is set")
    else:
        blk = cd[pr:cd.find("}", pr) + 1]
        for need in ("q_snprintf(rg_refused,", "SDL_DestroyGPUDevice(rg_dev);", "rg_dev=NULL;",
                     "SDL_ReleaseWindowFromGPUDevice(rg_dev,window);", "returnfalse;"):
            if need not in blk:
                errs.append("RG_CreateDevice: a probe miss must record why, release the window, destroy the "
                            "device and return false: missing %s" % need)
    # every refusal records why
    for m in re.finditer(r"returnfalse;", cd):
        blk_start = cd.rfind("{", 0, m.start())
        if "q_snprintf(rg_refused," not in cd[blk_start:m.start()]:
            errs.append("RG_CreateDevice: a refusal near ...%s... does not record why in rg_refused" %
                        cd[max(0, m.start() - 80):m.start()])

    # the probe asks exactly what the features ask
    tab = re.search(r"\} rg_auto_storage\[\] = \{(.*?)\n\};", dev, flags=re.S)
    probe = set(re.findall(r"\{\s*(GL_\w+)\s*,\s*(GL_\w+)\s*,\s*(GL_\w+)\s*,", tab.group(1))) if tab else set()
    feats = storage_calls(root, t)
    if not feats:
        errs.append("no R_StorageFormatOk call found in engine/h2shared: re-check the probe's table")
    elif probe != feats:
        errs.append("rg_auto_storage must be exactly the R_StorageFormatOk calls the features make: "
                    "missing %s, extra %s" % (sorted(feats - probe), sorted(probe - feats)))

    # the default stays OpenGL, and renderer_status says how the start went
    vs = t[VIDSDL]
    if not re.search(r'#ifndef\s+R_RENDERER_DEFAULT\s*#define\s+R_RENDERER_DEFAULT\s+"opengl"', vs) or \
            re.search(r'#define\s+R_RENDERER_DEFAULT\s+"auto"', vs) or \
            not re.search(r'static cvar_t\s+r_renderer\s*=\s*\{"r_renderer",\s*R_RENDERER_DEFAULT,', vs):
        errs.append("gl_vidsdl.c: r_renderer's default must stay \"opengl\" on the desktop build: auto is "
                    "opt-in")
    rs = squash(function(vs, r"^static void GL_RendererStatus_f \(void\)\n\{", "GL_RendererStatus_f"))
    if "GL_PostProcess_GPUStatus();}RG_StartStatus();#endif" not in rs:
        errs.append("gl_vidsdl.c: renderer_status must print RG_StartStatus on either backend, outside the "
                    "R_GPU () arm")
    if "auto" not in vs[vs.find("/* Which renderer backend to start with"):vs.find("static cvar_t\tr_renderer")]:
        errs.append("gl_vidsdl.c: r_renderer's help comment must describe auto")
    va = squash(function(vs, r"^qboolean VID_RendererAuto \(void\)\n\{", "VID_RendererAuto"))
    if va != "qbooleanVID_RendererAuto(void){#ifdefUSE_SDL_GPUreturnRG_AutoDecided();#elsereturnfalse;#endif}":
        errs.append("gl_vidsdl.c: VID_RendererAuto must be RG_AutoDecided () under USE_SDL_GPU, false elsewhere")
    sw = squash(function(t[SOFTWEB], r"^qboolean VID_RendererAuto \(void\)\n\{", "VID_RendererAuto (web)"))
    if sw != "qbooleanVID_RendererAuto(void){returnfalse;}":
        errs.append("vid_soft_web.c: the software build has no SDL_GPU, so auto never decides there")

    # the menu
    mn = t[MENU]
    arr = re.search(r"static const char \*available_renderers\[\] = \{(.*?)\n\};", mn, flags=re.S)
    if not arr:
        errs.append("menu.c: available_renderers is gone")
    else:
        a = strip_c_comments(arr.group(1))
        m = re.search(r'#ifdef USE_SDL_GPU\s*#ifdef RG_ONLY(.*?)#else(.*?)#endif\s*#else(.*?)#endif', a, re.S)
        pre = a[:a.find("#ifdef USE_SDL_GPU")]
        if not m or '"auto"' not in m.group(2) or "#define M_RENDERER_AUTO" not in m.group(2):
            errs.append('menu.c: the desktop SDL_GPU arm of available_renderers must offer "auto" and define '
                        "M_RENDERER_AUTO")
        elif '"auto"' in m.group(1) + m.group(3) + pre or a.count('"auto"') != 1:
            errs.append('menu.c: "auto" belongs to the desktop SDL_GPU build alone (not RG_ONLY, GLES, WEBSOFT '
                        "or a build without SDL_GPU, where it would start GL anyway)")
        elif m.group(2).find('"auto"') < m.group(2).find('"vulkan"'):
            errs.append('menu.c: "auto" comes after the explicit drivers in the cycle')
    labels = dict(re.findall(r'if \(!strcmp \(name, "(\w+)"\)\)\s*return "([^"]+)";',
                             function(mn, r"^static const char \*M_RendererLabel \(", "M_RendererLabel")))
    if labels.get("auto") != "Auto":
        errs.append('menu.c: M_RendererLabel must name auto "Auto"')
    av = function(mn, r"^static const char \*M_RendererAutoValue \(void\)\n\{", "M_RendererAutoValue")
    sav = squash(av)
    pend = re.search(r'if\(!VID_RendererAuto\(\)\)return"([^"]*)";', sav)
    fmt = re.search(r'returnva\("([^"]*)",strcmp\(now,"direct3d12"\)\?M_RendererLabel\(now\):"([^"]*)"\);', sav)
    if not pend or not fmt:
        errs.append("menu.c: M_RendererAutoValue must mark auto pending when auto did not decide this run, and "
                    "otherwise name what it chose")
    else:
        if "*" not in pend.group(1):
            errs.append("menu.c: an auto that did not decide this run takes effect after restart: mark it \"*\"")
        shown = [pend.group(1)] + [fmt.group(1).replace("%s", labels.get(n, n)) for n in ("opengl", "vulkan")] + \
            [fmt.group(1).replace("%s", fmt.group(2))]
        for s in shown:
            if len(s) > 12:
                errs.append('menu.c: the Renderer value "%s" overruns the 12 columns right of x=220' % s)
    for s in re.findall(r'"([^"]*)"', function(mn, r"^static const char \*M_Rendering_Note \(", "M_Rendering_Note")):
        if len(s) > 40 and s != "auto":
            errs.append('menu.c: the note "%s" overruns the 40-column panel' % s)
    note = squash(strip_c_comments(function(mn, r"^static const char \*M_Rendering_Note \(", "M_Rendering_Note")))
    if 'if(!strcmp(Cvar_VariableString("r_renderer"),"auto")){if(VID_RendererAuto())return"Auto:SDL_GPUifsupported,elseOpenGL";' \
            'if(COM_CheckParm("-gpu"))return' not in note:
        errs.append("menu.c: the Renderer row's note must explain auto")
    draw = squash(function(mn, r"^static void M_Rendering_Draw \(void\)\n\{", "M_Rendering_Draw"))
    da, dv = draw.find('if(!strcmp(cur,"auto"))M_PrintWhite(220,92+8*REND_RENDERER,M_RendererAutoValue());'), \
        draw.find("if(!strcmp(cur,VID_RendererName()))")
    if not (0 <= da < dv):
        errs.append("menu.c: the Renderer row must draw auto's value ahead of the VID_RendererName compare, "
                    "which would mark auto pending for ever")

    # docs and CI
    rd = t[README]
    sec = rd[rd.find("### SDL_GPU renderer (opt-in, experimental)"):]
    sec = sec[:sec.find("\n### ", 5)]
    if "r_renderer auto" not in sec or "renderer_status" not in sec:
        errs.append('README.md: the "SDL_GPU renderer (opt-in, experimental)" section must describe '
                    "r_renderer auto and where to see its choice (renderer_status)")
    pl = t[PLAN]
    if "r_renderer auto" not in pl or "RG_AutoProbe" not in pl or "test_renderer_auto.py" not in pl:
        errs.append("docs/SDL_GPU_PLAN.md must record r_renderer auto, its probe and this test")
    if "python3 tools/test_renderer_auto.py" not in t[LINT]:
        errs.append("lint.yml must run tools/test_renderer_auto.py")
    return errs


def read_all(root):
    return {rel: (root / rel).read_text(errors="replace")
            for rel in (DEVICE, VIDSDL, SOFTWEB, MENU, README, PLAN, LINT)}


def run(root, t, cc):
    return source_checks(root, t) + behaviour(t[DEVICE], cc)


# Each mutant must make run() report at least one failure.
MUTANTS = [
    ("RG_Requested ignores auto", DEVICE,
     "RG_RendererDriver () != NULL || RG_RendererAuto ();", "RG_RendererDriver () != NULL;"),
    ("auto overrides -gpu", DEVICE,
     'return RG_RendererAuto () && !COM_CheckParm ("-gpu");', "return RG_RendererAuto ();"),
    ("auto decides under RG_ONLY", DEVICE,
     "#ifdef RG_ONLY\n\treturn false;\n#else\n\treturn RG_RendererAuto ()",
     "#ifdef RG_ONLY\n\treturn RG_RendererAuto ();\n#else\n\treturn RG_RendererAuto ()"),
    ("auto matches a prefix", DEVICE,
     'return !strcmp (Cvar_VariableString ("r_renderer"), "auto");',
     'return !strncmp (Cvar_VariableString ("r_renderer"), "auto", 1) || !strcmp (Cvar_VariableString ("r_renderer"), "Auto");'),
    ("auto takes the D3D12 fallback", DEVICE, "!driver && !rg_auto_decided && (RG_EmbeddedFormats", "!driver && (RG_EmbeddedFormats"),
    ("probe after rg_active", DEVICE,
     "if (rg_auto_decided && !RG_AutoProbe (miss, sizeof(miss)))",
     "rg_active = true;\n\tif (rg_auto_decided && !RG_AutoProbe (miss, sizeof(miss)))"),
    ("probe miss keeps the device", DEVICE,
     "\t\tSDL_DestroyGPUDevice (rg_dev);\n\t\trg_dev = NULL;\n\t\trg_win = NULL;\n\t\trg_headless = false;\n\t\trg_vk_max2d = 0;",
     "\t\trg_win = NULL;\n\t\trg_headless = false;\n\t\trg_vk_max2d = 0;"),
    ("a refusal records no reason", DEVICE,
     '\t\tq_snprintf (rg_refused, sizeof(rg_refused), "cannot claim the window (%s)", SDL_GetError ());\n', ""),
    ("textures floor at 4096", DEVICE, "if (RG_MaxTextureSize () < 16384)", "if (RG_MaxTextureSize () < 4096)"),
    ("no MSAA check", DEVICE, 'RG_AutoMiss (why, n, "no 4x MSAA for the scene\'s formats");', ";"),
    ("blend support not asked", DEVICE, "||\n\t\t    !RG_FormatBlends (rg_auto_blend[i].fmt))", ")"),
    ("D16 filtering not asked", DEVICE, "if (!RG_DepthFiltersLinear (SDL_GPU_TEXTUREFORMAT_D16_UNORM))", "if (0)"),
    ("Vulkan limits not asked", DEVICE, "(rg_vk_max2d <= 0 || !RG_FormatBlendsAsked () || !RG_DepthFiltersAsked ())", "(0)"),
    ("a named non-Vulkan driver passes", DEVICE, 'if (strcmp (RG_DriverName (), "vulkan"))\n\t{', 'if (0)\n\t{'),
    ("failure message reads the live cvar", DEVICE, "\tif (rg_auto_decided)\n\t\tSys_Error", "\tif (RG_RendererAuto ())\n\t\tSys_Error"),
    ("a storage format dropped", DEVICE,
     '\t{ GL_R32F,\tGL_TEXTURE_2D,\tGL_WRITE_ONLY,\t"R32F storage (Hi-Z)" },\n', ""),
    ("-gpu over auto: run without -gpu alone", DEVICE,
     '(RG_RendererDriver () || RG_RendererAuto ())', "RG_RendererDriver ()"),
    ("fallback says nothing", DEVICE,
     'Con_Printf ("[RENDERER] r_renderer auto: OpenGL, because %s\\n",', 'Con_Printf ("%.0s",'),
    ("chosen driver unsaid", DEVICE,
     'Con_Printf ("[RENDERER] r_renderer auto: SDL_GPU on %s; the device passed the probe (%s)\\n",',
     'Con_Printf ("[RENDERER] SDL_GPU %s (%s)\\n",'),
    ("the default becomes auto", VIDSDL, '#define R_RENDERER_DEFAULT\t"opengl"', '#define R_RENDERER_DEFAULT\t"auto"'),
    ("status only under R_GPU", VIDSDL,
     "\t\tGL_PostProcess_GPUStatus ();\n\t}\n\tRG_StartStatus ();",
     "\t\tGL_PostProcess_GPUStatus ();\n\t\tRG_StartStatus ();\n\t}"),
    ("web build says auto decided", SOFTWEB,
     "qboolean VID_RendererAuto (void)\n{\n\treturn false;", "qboolean VID_RendererAuto (void)\n{\n\treturn true;"),
    ("auto offered on WEBSOFT", MENU, '#if defined(WEBSOFT)\n\t"software",', '#if defined(WEBSOFT)\n\t"software",\n\t"auto",'),
    ("auto label too wide", MENU, 'return va ("Auto: %s",', 'return va ("Auto (SDL_GPU if supported): %s",'),
    ("Direct3D 12 spelled out", MENU, ': "D3D12");', ': "Direct3D 12");'),
    ("pending auto unmarked", MENU, 'return "Auto*";', 'return "Auto";'),
    ("auto note too long", MENU, '"Auto: SDL_GPU if supported, else OpenGL"',
     '"Auto: SDL_GPU if the device supports it, else OpenGL"'),
    ("auto drawn after the compare", MENU,
     '#ifdef M_RENDERER_AUTO\n\t\tif (!strcmp (cur, "auto"))\n\t\t\tM_PrintWhite (220, 92 + 8*REND_RENDERER, M_RendererAutoValue ());\n\t\telse\n#endif\n', ""),
    ("README silent", README, "- `r_renderer auto` (the menu's", "- `r_renderer` (the menu's"),
    ("lint.yml does not run it", LINT, "python3 tools/test_renderer_auto.py", "true"),
]


def mutants(root, t, cc):
    errs = []
    for name, rel, old, new in MUTANTS:
        if old not in t[rel]:
            errs.append("self-test: mutant \"%s\" cannot find its text in %s" % (name, rel))
            continue
        m = dict(t)
        m[rel] = t[rel].replace(old, new)
        if not run(root, m, cc):
            errs.append("self-test: mutant \"%s\" passed; the checks miss it" % name)
    return errs


def main():
    cc = compiler()
    if not cc:
        print("FAIL: no C compiler")
        return 1
    t = read_all(ROOT)
    errs = run(ROOT, t, cc)
    if not errs and "--no-mutants" not in sys.argv:
        errs = mutants(ROOT, t, cc)
    for e in errs:
        print("FAIL:", e)
    if errs:
        return 1
    print("test_renderer_auto: OK (decision code on desktop and RG_ONLY, source pins, %d mutants caught)" %
          (0 if "--no-mutants" in sys.argv else len(MUTANTS)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
