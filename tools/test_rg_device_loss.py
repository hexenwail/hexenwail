#!/usr/bin/env python3
"""A failing SDL_GPU device ends the run cleanly instead of spinning on it.

Before this, every SDL_GPU failure in a frame (no command buffer, a submit
or a fence wait failing, the swapchain refusing a texture) was logged a few
times and then ignored: a lost device (VK_ERROR_DEVICE_LOST, a removed D3D12
device) left the client running forever on a device that never draws again.
SDL_GPU and GL cannot trade places in a running process (the GL entry points
are rg_null.c's for its life, docs/SDL_GPU_PLAN.md decision 5), so the way
out is a clean exit that says how to start on GL.

rg_frame.c funnels every such failure through RGF_Fail and judges each frame
once, in RGF_FrameHealth, on every way out of RG_Frame_End.  This lifts
RGF_Fail, RGF_FrameHealth, RG_Frame_FaultInject and RGF_FaultFence, compiles
them against a fake SDL, and checks:

  * a short streak of failed frames (3, and 29) is skipped silently: no
    Con_Printf, no failover, and one clean frame resets the count;
  * RGF_FAIL_FRAMES (30) failed frames in a row call RG_DeviceFailed once,
    with the count and the streak's first error, not a later one;
  * frames with nothing failed (a minimised window, whose acquire succeeds
    with a NULL texture) never count, however many;
  * gpu_fault_inject N fails exactly N frames' worth and then stops; a
    negative arm is none;
  * RGF_FaultFence waits on an injected submit's fence before releasing it
    and reports NULL with SDL's error set; with no fault it hands the fence
    back untouched;

and, from the source:

  * every command-buffer acquire, submit, fence wait and swapchain acquire in
    rg_frame.c reports through RGF_Fail, and none through RGF_Warn;
  * RG_Frame_End calls RGF_FrameHealth on each of its ways out;
  * gpu_fault_inject reaches the swapchain acquire (headless or not) and
    every submit, and costs one integer test when 0;
  * rg_device.c's gpu_fault_inject is test-only (CVAR_NONE, default 0,
    registered with its callback), and RG_DeviceFailed prints SDL's error
    once and ends through Sys_Error with the way to start on GL: "run
    without -gpu" under -gpu, "+r_renderer opengl" when the Rendering menu
    chose the driver or r_renderer auto did, and no GL advice where there
    is no GL (RG_ONLY);
  * docs/SDL_GPU_PLAN.md has the "Failure handling" note.

Stock python3 and a C compiler; extended.yml.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FRAME = ROOT / "engine/h2shared/rg_frame.c"
DEVICE = ROOT / "engine/h2shared/rg_device.c"
PLAN = ROOT / "docs/SDL_GPU_PLAN.md"

PRELUDE = r'''
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
#define q_snprintf snprintf
typedef struct SDL_GPUDevice SDL_GPUDevice;
typedef struct SDL_GPUFence { int signalled, released, waited_before_release; } SDL_GPUFence;
static SDL_GPUDevice *rg_dev;
static char sdl_err[128] = "none";
static int failures, printfs, dprintfs, failovers, failover_frames;
static char failover_err[256];
#define CHECK(c, what) do { if (!(c)) { printf ("FAIL line %d: %s\n", __LINE__, what); failures++; } } while (0)
static const char *SDL_GetError (void) { return sdl_err; }
static qboolean SDL_SetError (const char *e) { snprintf (sdl_err, sizeof(sdl_err), "%s", e); return false; }
static void Con_Printf (const char *fmt, ...) { (void) fmt; printfs++; }
static void Con_DPrintf (const char *fmt, ...) { (void) fmt; dprintfs++; }
static void RG_DeviceFailed (int frames, const char *err)
{
	failovers++;
	failover_frames = frames;
	snprintf (failover_err, sizeof(failover_err), "%s", err);
}
static qboolean SDL_WaitForGPUFences (SDL_GPUDevice *d, qboolean all, SDL_GPUFence *const *f, unsigned n)
{
	unsigned i;
	(void) d; (void) all;
	for (i = 0; i < n; i++)
	{
		CHECK (!f[i]->released, "a fence is waited on before its release");
		f[i]->signalled = 1;
	}
	return true;
}
static void SDL_ReleaseGPUFence (SDL_GPUDevice *d, SDL_GPUFence *f)
{
	(void) d;
	f->waited_before_release = f->signalled;
	f->released++;
}
'''

HARNESS = r'''
/* one frame: `fail` its RGF_Fail calls, with SDL's error `err`, then judged */
static void frame (int fail, const char *err)
{
	int i;
	for (i = 0; i < fail; i++)
	{
		SDL_SetError (err);
		RGF_Fail ("submit failed");
	}
	RGF_FrameHealth ();
}

static void reset (void)
{
	rgf_frame_failed = false;
	rgf_failed_frames = rgf_fault_frames = 0;
	printfs = dprintfs = failovers = failover_frames = 0;
	failover_err[0] = 0;
}

int main (void)
{
	int i;
	SDL_GPUFence f1 = { 0, 0, 0 }, *got;
	char want[128];	/* sdl_err's size: GCC 16 flags a %s into less */

	CHECK (RGF_FAIL_FRAMES == 30, "RGF_FAIL_FRAMES is 30");

	/* 3 failed frames, then a good one: skipped, silent, reset */
	reset ();
	for (i = 0; i < 3; i++)
		frame (2, "VK_ERROR_OUT_OF_DATE_KHR");
	CHECK (rgf_failed_frames == 3, "three failed frames counted as three, not per failure");
	frame (0, "");
	CHECK (failovers == 0, "a 3-frame streak does not fail over");
	CHECK (printfs == 0, "a 3-frame streak prints nothing at the console's normal level");
	CHECK (rgf_failed_frames == 0, "a clean frame resets the streak");

	/* RGF_FAIL_FRAMES - 1, twice, separated by a clean frame: never */
	reset ();
	for (i = 0; i < RGF_FAIL_FRAMES - 1; i++)
		frame (1, "e");
	frame (0, "");
	for (i = 0; i < RGF_FAIL_FRAMES - 1; i++)
		frame (1, "e");
	CHECK (failovers == 0, "streaks one short of RGF_FAIL_FRAMES, apart, never fail over");
	CHECK (printfs == 0, "and print nothing");

	/* RGF_FAIL_FRAMES in a row: once, with the first error */
	reset ();
	frame (1, "VK_ERROR_DEVICE_LOST");
	for (i = 1; i < RGF_FAIL_FRAMES - 1; i++)
		frame (3, "later");
	CHECK (failovers == 0, "no failover before the RGF_FAIL_FRAMES-th failed frame");
	frame (1, "later");
	CHECK (failovers == 1, "RGF_FAIL_FRAMES failed frames in a row fail over");
	CHECK (failover_frames == RGF_FAIL_FRAMES, "RG_DeviceFailed is told how many frames failed");
	CHECK (strcmp (failover_err, "submit failed: VK_ERROR_DEVICE_LOST") == 0,
	       "RG_DeviceFailed gets the streak's first error with what failed");
	CHECK (printfs == 0, "RGF_FrameHealth leaves the message to RG_DeviceFailed");

	/* a minimised window: nothing fails, for ever */
	reset ();
	for (i = 0; i < 100000; i++)
		frame (0, "");
	CHECK (failovers == 0 && rgf_failed_frames == 0, "frames with no failure never count");

	/* the next streak records its own first error */
	reset ();
	frame (1, "old");
	frame (0, "");
	frame (1, "new");
	for (i = 1; i < RGF_FAIL_FRAMES; i++)
		frame (1, "later");
	CHECK (failovers == 1 && strcmp (failover_err, "submit failed: new") == 0,
	       "a recovered streak's error does not leak into the next one");

	/* gpu_fault_inject's arm */
	reset ();
	RG_Frame_FaultInject (3);
	CHECK (rgf_fault_frames == 3, "gpu_fault_inject 3 arms three frames");
	for (i = 0; i < 3; i++)
	{
		CHECK (rgf_fault_frames > 0, "the armed frames see the fault");
		frame (1, "gpu_fault_inject");
	}
	CHECK (rgf_fault_frames == 0, "the fault ends after its frames");
	frame (0, "");
	CHECK (rgf_failed_frames == 0 && failovers == 0, "a 3-frame fault recovers");
	RG_Frame_FaultInject (-5);
	CHECK (rgf_fault_frames == 0, "a negative arm is none");
	frame (0, "");
	CHECK (rgf_fault_frames == 0, "the count never goes below 0");

	/* RGF_FaultFence */
	reset ();
	got = RGF_FaultFence (&f1);
	CHECK (got == &f1 && !f1.released, "no fault: the fence is handed back untouched");
	RG_Frame_FaultInject (1);
	got = RGF_FaultFence (&f1);
	CHECK (got == NULL, "an injected submit reports no fence");
	CHECK (f1.released == 1, "its fence is released once");
	CHECK (f1.waited_before_release, "after being waited on");
	snprintf (want, sizeof(want), "%s", SDL_GetError ());
	CHECK (strcmp (want, "gpu_fault_inject") == 0, "SDL's error names the injection");
	got = RGF_FaultFence (NULL);
	CHECK (got == NULL, "a submit that really failed stays failed");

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
    brace = text.index("{", m.end())
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[m.start():end]


def squash(s):
    return re.sub(r"\s+", "", s)


def functions_calling(text, call):
    """Names of the top-level functions in `text` whose bodies call `call`."""
    out = []
    for m in re.finditer(r"^[A-Za-z_][^\n;=(]*?\b(\w+)\s*\([^;{]*\)\s*\n\{", text, flags=re.M):
        depth, end = 1, m.end()
        while depth:
            depth += (text[end] == "{") - (text[end] == "}")
            end += 1
        body = text[m.start():end]
        if re.search(r"\b%s\s*\(" % re.escape(call), body):
            out.append((m.group(1), body))
    return out


def source_checks(frame, device, plan):
    errs = []

    # every device-level call reports through RGF_Fail, never RGF_Warn
    for call in ("SDL_AcquireGPUCommandBuffer", "SDL_SubmitGPUCommandBuffer",
                 "SDL_SubmitGPUCommandBufferAndAcquireFence", "SDL_WaitAndAcquireGPUSwapchainTexture"):
        users = functions_calling(frame, call)
        if not users:
            errs.append("rg_frame.c no longer calls %s: re-check the device-failure path" % call)
        for name, body in users:
            if "RGF_Fail (" not in body:
                errs.append("%s: a failed %s must report through RGF_Fail (the device-failure count)" %
                            (name, call))
    for name, body in functions_calling(frame, "SDL_WaitForGPUFences"):
        if name == "RGF_FaultFence":
            continue
        if "RGF_Fail (" not in body:
            errs.append("%s: a failed SDL_WaitForGPUFences must report through RGF_Fail" % name)
    for pat in (r"RGF_Warn\s*\(\s*\"SDL_GPU: submit failed", r"RGF_Warn\s*\(\s*\"SDL_GPU: no command buffer",
                r"RGF_Warn\s*\(\s*\"SDL_GPU: waiting for", r"Con_DPrintf\s*\(\s*\"SDL_GPU: no swapchain"):
        if re.search(pat, frame):
            errs.append("rg_frame.c still logs a frame failure without counting it: /%s/" % pat)

    # RG_Frame_End judges each frame on every way out
    end = function(frame, r"^void RG_Frame_End \(", "RG_Frame_End")
    returns = [m.start() for m in re.finditer(r"\breturn\s*;", end)]
    for r in returns:
        before = end[:r].rstrip()
        if not before.endswith("RGF_FrameHealth ();"):
            errs.append("RG_Frame_End: every early return must come right after RGF_FrameHealth ()")
    tail = end.rstrip()[:-1].rstrip()
    if not tail.endswith("RGF_FrameHealth ();"):
        errs.append("RG_Frame_End must end with RGF_FrameHealth (): the frame is judged once it is submitted")
    if squash(end).count("RGF_FrameHealth();") != len(returns) + 1:
        errs.append("RG_Frame_End must call RGF_FrameHealth exactly once per way out")

    # the injection reaches the acquire (headless too) and every submit
    s = squash(end)
    inj, head = s.find("if(show&&rgf_fault_frames)"), s.find("elseif(show&&rg_headless)")
    if inj < 0 or head < 0 or inj > head:
        errs.append("RG_Frame_End: gpu_fault_inject must fail the acquire ahead of the headless arm, "
                    "so -gpuheadless runs see it")
    # a NULL texture with success (minimised, occluded, swapchain rebuilt) never counts:
    # the acquire's one real RGF_Fail is keyed on SDL returning false
    if 'if(!SDL_WaitAndAcquireGPUSwapchainTexture(rgf_cmd,rg_win,&swap,&sw,&sh))RGF_Fail("noswapchaintexture");' \
            not in s or s.count("RGF_Fail(") != 2:
        errs.append("RG_Frame_End: only a false acquire (and gpu_fault_inject) may fail the frame; a NULL "
                    "texture with success is a minimised window and must never count")
    if 'if(show&&rgf_fault_frames){SDL_SetError("gpu_fault_inject");RGF_Fail(' not in s:
        errs.append("RG_Frame_End: an injected acquire must set SDL's error and report through RGF_Fail")
    for name, rx in (("RGF_Submit", r"^static void RGF_Submit \("),
                     ("RGF_SubmitMidFrame", r"^static qboolean RGF_SubmitMidFrame \(")):
        b = squash(function(frame, rx, name))
        if "fence=SDL_SubmitGPUCommandBufferAndAcquireFence(rgf_cmd);if(rgf_fault_frames)" \
                "fence=RGF_FaultFence(fence);" not in b:
            errs.append("%s: gpu_fault_inject must reach its submit (RGF_FaultFence), behind one "
                        "integer test" % name)
    split = squash(function(frame, r"^static qboolean RGF_DescSplit \(", "RGF_DescSplit"))
    if "ok=SDL_SubmitGPUCommandBuffer(rgf_cmd);if(ok&&rgf_fault_frames)ok=SDL_SetError(" not in split:
        errs.append("RGF_DescSplit: gpu_fault_inject must reach its submit")
    init = squash(function(frame, r"^void RG_Frame_Init \(", "RG_Frame_Init"))
    if "rgf_failed_frames=rgf_fault_frames=0;" not in init or "rgf_frame_failed=false;" not in init:
        errs.append("RG_Frame_Init must start a device with no failure streak and no armed fault")

    # rg_device.c: the cvar and the failover
    m = re.search(r'static cvar_t\s+gpu_fault_inject\s*=\s*\{\s*"gpu_fault_inject"\s*,\s*"0"\s*,\s*CVAR_NONE\s*\}',
                  device)
    if not m:
        errs.append('rg_device.c: gpu_fault_inject must be {"gpu_fault_inject", "0", CVAR_NONE}: '
                    "test-only, never archived")
    init = squash(function(device, r"^void RG_Init \(", "RG_Init"))
    if "Cvar_RegisterVariable(&gpu_fault_inject);" not in init or \
            "Cvar_SetCallback(&gpu_fault_inject,RG_FaultInject_f);" not in init:
        errs.append("RG_Init must register gpu_fault_inject with its callback")
    cb = squash(function(device, r"^static void RG_FaultInject_f \(", "RG_FaultInject_f"))
    if cb != squash('static void RG_FaultInject_f (cvar_t *var) { if (var->integer <= 0) return; '
                    'RG_Frame_FaultInject (var->integer); Cvar_SetQuick (var, "0"); }'):
        errs.append("RG_FaultInject_f must arm a positive count and read 0 again (a trigger)")
    df = function(device, r"^void RG_DeviceFailed \(", "RG_DeviceFailed")
    sdf = squash(df)
    if sdf.count("Con_Printf(") != 1 or "err);" not in sdf.split("#ifdef")[0]:
        errs.append("RG_DeviceFailed must print one console line carrying the error")
    want = [
        '#ifdefRG_ONLYSys_Error("SDL_GPU(%s)failed:%s;thisbuildhasnootherrenderer",RG_DriverName(),err);#else',
        'if(COM_CheckParm("-gpu")&&(RG_RendererDriver()||RG_RendererAuto()))'
        'Sys_Error("-gpufailed:%s;runwithout-gpuandwith+r_rendereropengl",err);'
        'if(COM_CheckParm("-gpu"))Sys_Error("-gpufailed:%s;runwithout-gpu",err);',
        'if(rg_auto_decided)Sys_Error("the%srenderer(r_rendererauto)failed:%s;startwith+r_rendereropengl",'
        'RG_DriverName(),err);',
        'Sys_Error("the%srendererfailed:%s;startwith+r_rendereropengl",RG_DriverName(),err);#endif',
    ]
    for w in want:
        if w not in sdf:
            errs.append("RG_DeviceFailed must end the run through Sys_Error with the way to start on GL: "
                        "missing %s" % w)

    if not re.search(r"^#+ Failure handling", plan, flags=re.M) or "gpu_fault_inject" not in plan:
        errs.append('docs/SDL_GPU_PLAN.md needs its "Failure handling" note, naming gpu_fault_inject')
    return errs


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    frame = FRAME.read_text()
    device = DEVICE.read_text()
    try:
        m = re.search(r"^#define RGF_FAIL_FRAMES\s+\d+\s*$", frame, flags=re.M)
        if not m:
            raise AssertionError("RGF_FAIL_FRAMES")
        state = re.search(r"^static qboolean\trgf_frame_failed;\n(?:.*\n){1,4}?static int\trgf_fault_frames;$",
                          frame, flags=re.M)
        if not state:
            raise AssertionError("the failure state (rgf_frame_failed .. rgf_fault_frames)")
        parts = [
            m.group(0),
            state.group(0),
            function(frame, r"^static void RGF_Fail \(", "RGF_Fail"),
            function(frame, r"^static void RGF_FrameHealth \(", "RGF_FrameHealth"),
            function(frame, r"^void RG_Frame_FaultInject \(", "RG_Frame_FaultInject"),
            function(frame, r"^static SDL_GPUFence \*RGF_FaultFence \(", "RGF_FaultFence"),
        ]
        errs = source_checks(frame, device, PLAN.read_text())
    except (AssertionError, ValueError) as e:
        sys.exit("FAIL: cannot lift the device-failure path: %s" % e)
    for e in errs:
        print("FAIL: " + e)
    if errs:
        sys.exit(1)
    src = PRELUDE + "\n".join(parts) + "\n" + HARNESS
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / "h.c"
        c.write_text(src)
        exe = Path(td) / "h"
        r = subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-Wno-unused-function", "-o", str(exe), str(c)],
                           capture_output=True, text=True)
        if r.returncode:
            sys.exit("FAIL: the device-failure path does not build against the harness:\n" + r.stderr[-4000:])
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode or "ok" not in r.stdout:
            sys.exit("FAIL: the device-failure path:\n" + r.stdout[-4000:])
    print("PASS a failing SDL_GPU device ends the run cleanly: short streaks skipped silently and reset, "
          "30 failed frames in a row fail over once with the first error, idle frames never count, "
          "gpu_fault_inject fails exactly its frames and waits out its fences, every acquire/submit/wait "
          "reports through RGF_Fail, RG_Frame_End judges every way out, the failover says how to start on GL")


if __name__ == "__main__":
    main()
