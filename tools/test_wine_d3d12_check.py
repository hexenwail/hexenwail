#!/usr/bin/env python3
"""tools/wine-d3d12-check.sh's verdict, and what it leans on in the engine.

The check runs the win64 build under Wine on lavapipe, D3D12 (vkd3d) against
Vulkan, which CI cannot do.  What CI can do is hold the pieces still:

  * wine_d3d12_verdict.py, against fake run directories (tiny PNGs, canned
    qconsole.log / engine.stdout / rc / errorbox.txt): a clean set passes,
    and each fault fails with its own message: the #634 guard's a03 != a04,
    anisotropy doing nothing trilinear, a D3D12 frame off its Vulkan twin, a
    frame lavapipe draws differently (a04) NOT failing, a dropped draw, a
    routed call unhandled, a vkd3d err: line, a missed recovery, the fatal
    run exiting 0 or its box unanswered or anything running after it, a
    missing shot, a run not run;
  * its PNG reader, on every filter type, against the pixels written;
  * the engine strings and numbers it matches: sys_win.c's MessageBox title
    (ENGINE_NAME " Error", what wine-drive.sh answers), RGF_FAIL_FRAMES 30
    (the fault steps' 29 and 30), rg_frame.c's recovery print, rg_device.c's
    failure print and Sys_Error text, and the #634 guard itself;
  * the steps files: each run's exists, steps2cfg.py takes it, and every
    shot the verdict names is one it takes;
  * wine-drive.sh answers the error box and stops watching after the run;
    wine-d3d12-check.sh reads the engine's rc from wine-drive.sh's summary
    line and refuses a hardware ICD.

  python3 tools/test_wine_d3d12_check.py [verdict.py]

The optional argument judges with another copy of the verdict (mutations).
"""
from pathlib import Path
import importlib.util
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT / "tools"
VERDICT = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else TOOLS / "wine_d3d12_verdict.py"

spec = importlib.util.spec_from_file_location("verdict", VERDICT)
V = importlib.util.module_from_spec(spec)
spec.loader.exec_module(V)

failures = []


def check(cond, what):
    if not cond:
        failures.append(what)


def write_png(path, w, h, pixels, filters=(0,), channels=3):
    """pixels: bytes of w*h*channels; each row uses filters[y % len]."""
    stride = w * channels
    raw = bytearray()
    prev = bytes(stride)
    for y in range(h):
        line = pixels[y * stride:(y + 1) * stride]
        f = filters[y % len(filters)]
        out = bytearray(stride)
        for x in range(stride):
            a = line[x - channels] if x >= channels else 0
            b = prev[x]
            c = prev[x - channels] if x >= channels else 0
            if f == 0:
                p = 0
            elif f == 1:
                p = a
            elif f == 2:
                p = b
            elif f == 3:
                p = (a + b) >> 1
            else:
                pp = a + b - c
                pa, pb, pc = abs(pp - a), abs(pp - b), abs(pp - c)
                p = a if pa <= pb and pa <= pc else b if pb <= pc else c
            out[x] = (line[x] - p) & 255
        raw += bytes([f]) + out
        prev = line

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    ctype = 2 if channels == 3 else 6
    data = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, ctype, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(bytes(raw))) + chunk(b"IEND", b""))
    Path(path).write_bytes(data)


W, H = 8, 6


def image(seed):
    return bytes(((i * 37 + seed * 101) ^ (i >> 3)) & 255 for i in range(W * H * 3))


def noisy(seed, amount):
    """image(seed) with every 7th byte moved by `amount`."""
    b = bytearray(image(seed))
    for i in range(0, len(b), 7):
        b[i] = (b[i] + amount) & 255
    return bytes(b)


def steps_shots(steps):
    return [l.split(None, 1)[1].strip() for l in (TOOLS / steps).read_text().splitlines()
            if l.startswith("shot ")]


def make_run(out, name, steps, driver):
    d = Path(out) / name
    (d / "shots").mkdir(parents=True)
    (d / "base").mkdir()
    fatal = name == "fault-fatal-dx"
    shots = steps_shots(steps)
    (d / "names.txt").write_text("\n".join(shots) + "\n")
    taken = [s for s in shots if s != "f99-never"]
    for i, s in enumerate(taken):
        px = image(i)
        if s == "a02-trilinear-af16":
            px = noisy(0, 9)	# anisotropy changed the trilinear frame
        if s == "a04-nearestmiplinear-af16":
            px = image(2)	# == a03 (index 2): the guard held
        write_png(d / "shots" / (s + ".png"), W, H, px)
    log = ["SDL_GPU: %s on x, present vsync, debug off, shaders from x, textures to 16384" % driver]
    if fatal:
        # it never reaches renderer_status: nothing may be asked of that
        log += ["SDL_GPU: direct3d12 failed 30 frames in a row (no swapchain texture: gpu_fault_inject)",
                "FATAL ERROR: " + V.FATAL_MSG]
        (d / "errorbox.txt").write_text("Hexenwail Error\n")
    else:
        log += ["[RENDERER] SDL_GPU driver=%s device=x present=vsync swapchain=SDR" % driver,
                "gpu_unrouted: 4 calls into 1 of 155 GL entry points",
                "gpu_unrouted: 0 routed calls the SDL_GPU backend did not handle, 0 kinds",
                "[RENDERER] SDL_GPU frame: scene 800x600, last frame 6 draws, 0 draws dropped, 505 frames"]
    if name == "fault-dx":
        log += ["SDL_GPU: recovered after 10 failed frames", "SDL_GPU: recovered after 29 failed frames"]
    (d / "base" / "qconsole.log").write_text("\n".join(log) + "\n")
    (d / "engine.stdout").write_text(
        "vkd3d:0024:warn:d3d12_command_list_ResourceBarrier Unhandled sub-resource idx 1.\n")
    (d / "rc").write_text("1\n" if fatal else "0\n")


def make_all(out):
    for name, steps, driver, _ in V.RUNS:
        make_run(out, name, steps, driver)


def verdict(out):
    fails, _ = V.judge(out, 50.0)
    return fails


def mutated(desc, mutate, want):
    with tempfile.TemporaryDirectory() as t:
        make_all(t)
        mutate(Path(t))
        fails = verdict(t)
        check(any(want in f for f in fails), "%s: want a failure naming %r, got %r" % (desc, want, fails))


def append(p, text):
    with open(p, "a") as f:
        f.write(text)


def test_verdict():
    with tempfile.TemporaryDirectory() as t:
        make_all(t)
        fails = verdict(t)
        check(fails == [], "a clean set of runs fails: %r" % fails)
        # a frame lavapipe draws differently is reported, not judged
        write_png(Path(t) / "aniso-vk/shots/a04-nearestmiplinear-af16.png", W, H, image(40))
        check(verdict(t) == [], "a04 off its Vulkan twin failed the verdict (lavapipe's own filtering)")
        r = subprocess.run([sys.executable, str(VERDICT), t], capture_output=True, text=True)
        check(r.returncode == 0 and "wine-d3d12-check: PASS" in r.stdout,
              "the CLI on a clean set: rc %d, %r" % (r.returncode, r.stdout[-200:]))

    shot = lambda t, run, s: t / run / "shots" / (s + ".png")
    mutated("the guard broken", lambda t: write_png(shot(t, "aniso-dx", "a04-nearestmiplinear-af16"),
                                                     W, H, noisy(2, 3)), "#634 guard")
    mutated("anisotropy inert", lambda t: write_png(shot(t, "aniso-dx", "a02-trilinear-af16"),
                                                     W, H, image(0)), "did nothing")
    mutated("D3D12 off Vulkan", lambda t: write_png(shot(t, "matrix4-dx", "m03-bloom-hdr"),
                                                     W, H, image(77)), "matrix4-dx/m03-bloom-hdr")
    mutated("dropped draws", lambda t: append(t / "matrix0-dx/base/qconsole.log", "3 draws dropped\n"),
            "draws dropped")
    mutated("unhandled routed calls", lambda t: (t / "aniso-vk/base/qconsole.log").write_text(
        "SDL_GPU: vulkan on x\n0 draws dropped\n"), "did not handle")
    mutated("vkd3d error", lambda t: append(t / "matrix0-dx/engine.stdout",
                                            "vkd3d:0024:err:vkd3d_create_image Failed.\n"), "vkd3d error")
    mutated("sampler create failed", lambda t: append(t / "aniso-dx/base/qconsole.log",
                                                      "SDL_GPU: sampler create failed (x)\n"), "sampler")
    mutated("wrong driver", lambda t: (t / "aniso-dx/base/qconsole.log").write_text(
        (t / "aniso-dx/base/qconsole.log").read_text().replace("direct3d12", "vulkan")), "start on direct3d12")
    mutated("no 29-frame recovery", lambda t: (t / "fault-dx/base/qconsole.log").write_text(
        (t / "fault-dx/base/qconsole.log").read_text().replace("after 29", "after 28")), "after 29")
    mutated("a short fault was fatal", lambda t: append(t / "fault-dx/base/qconsole.log", "-gpu failed: x\n"),
            "short fault")
    mutated("the fatal run exits 0", lambda t: (t / "fault-fatal-dx/rc").write_text("0\n"), "exit code 0")
    mutated("the fatal run times out", lambda t: (t / "fault-fatal-dx/rc").write_text("124\n"), "exit code 124")
    mutated("box unanswered", lambda t: (t / "fault-fatal-dx/errorbox.txt").unlink(), "Error box")
    mutated("ran past the fault", lambda t: write_png(shot(t, "fault-fatal-dx", "f99-never"), W, H, image(1)),
            "went on")
    mutated("no fatal message", lambda t: (t / "fault-fatal-dx/base/qconsole.log").write_text(
        "SDL_GPU: direct3d12 on x\n"), "30-frame")
    mutated("a shot missing", lambda t: shot(t, "matrix0-vk", "m07-restart1").unlink(), "shots missing")
    mutated("a run not run", lambda t: shutil.rmtree(t / "matrix4-vk"), "matrix4-vk: not run")
    mutated("a run exits 1", lambda t: (t / "matrix0-vk/rc").write_text("1\n"), "matrix0-vk: exit code 1")


def test_png():
    with tempfile.TemporaryDirectory() as t:
        # one busy image, and one of flat steps, whose Paeth predictors tie
        busy = bytes((i * 53 + (i // 24) * 7) & 255 for i in range(W * H * 3))
        flat = bytes((((i // 3) % W) // 3 * 40 + (i // (W * 3)) // 2 * 25) & 255 for i in range(W * H * 3))
        for px in (busy, flat):
            for filters in ((0,), (1,), (2,), (3,), (4,), (0, 1, 2, 3, 4)):
                p = os.path.join(t, "f.png")
                write_png(p, W, H, px, filters)
                w, h, c, got = V.read_png(p)
                check((w, h, c) == (W, H, 3) and got == px, "read_png: filters %r decode wrong" % (filters,))
        # left 0, up 30, up-left 20: Paeth's |p-a| ties |p-c| (10), and a wins
        tie = bytes([20] * 3 + [30] * 3 + [0] * 3 + [77] * 3)
        write_png(os.path.join(t, "tie.png"), 2, 2, tie, (4,))
        check(V.read_png(os.path.join(t, "tie.png"))[3] == tie, "read_png: a Paeth tie decodes wrong")
        rgba = bytes((i * 11) & 255 for i in range(W * H * 4))
        write_png(os.path.join(t, "a.png"), W, H, rgba, (4, 3), channels=4)
        check(V.read_png(os.path.join(t, "a.png"))[3] == rgba, "read_png: RGBA decodes wrong")
        a, b = os.path.join(t, "a1.png"), os.path.join(t, "b1.png")
        write_png(a, W, H, image(1))
        write_png(b, W, H, image(1))
        check(V.psnr(a, b) == float("inf"), "psnr of identical images is not inf")
        write_png(b, W, H, noisy(1, 1))
        v = V.psnr(a, b)
        # every 7th byte off by 1: MSE = 1/7 over the 3 channels
        check(abs(v - 10 * __import__("math").log10(255 * 255 * 7)) < 0.5, "psnr off: %r" % v)


def test_engine_contract():
    sysw = (ROOT / "engine/hexen2/sys_win.c").read_text()
    qdef = (ROOT / "engine/hexen2/quakedef.h").read_text()
    frame = (ROOT / "engine/h2shared/rg_frame.c").read_text()
    dev = (ROOT / "engine/h2shared/rg_device.c").read_text()
    res = (ROOT / "engine/h2shared/rg_resource.c").read_text()
    check(re.search(r'MessageBox\s*\(NULL, text, ENGINE_NAME " Error"', sysw),
          "sys_win.c's Sys_Error box is not titled ENGINE_NAME \" Error\" (wine-drive.sh answers that)")
    check(re.search(r'#define\s+ENGINE_NAME\s+"Hexenwail"', qdef), "ENGINE_NAME is not \"Hexenwail\"")
    m = re.search(r"#define\s+RGF_FAIL_FRAMES\s+(\d+)", frame)
    check(m and m.group(1) == "30", "RGF_FAIL_FRAMES is not 30 (sweep-d3d12-fault*.steps inject 29 and 30)")
    check('"SDL_GPU: recovered after %d failed frames\\n"' in frame, "rg_frame.c's recovery print moved")
    check('"SDL_GPU: %s failed %d frames in a row (%s)\\n"' in dev, "rg_device.c's failure print moved")
    check('Con_SafePrintf ("SDL_GPU: %s on %s, present %s,' in dev, "rg_device.c's start-up line moved")
    check('Sys_Error ("-gpu failed: %s; run without -gpu", err)' in dev, "rg_device.c's -gpu failed text moved")
    check(V.FATAL_MSG == "-gpu failed: no swapchain texture: gpu_fault_inject; run without -gpu",
          "the verdict's fatal message is not the engine's for an injected acquire")
    check('SDL_SetError ("gpu_fault_inject");\n\t\tRGF_Fail ("no swapchain texture");' in frame,
          "an injected acquire no longer fails as \"no swapchain texture: gpu_fault_inject\"")
    check(re.search(r'RG_AnisotropyNeedsTrilinear \(void\)\s*\{\s*return !strcmp \(RG_DriverName \(\), "direct3d12"\);',
                    dev), "RG_AnisotropyNeedsTrilinear is no longer D3D12's alone")
    check("!RG_AnisotropyNeedsTrilinear () ||" in res and "SDL_GPU_SAMPLERMIPMAPMODE_LINEAR)))" in res,
          "rg_resource.c's anisotropy guard changed")
    check("NEAREST_MIPMAP_LINEAR" in (TOOLS / "sweep-d3d12-aniso.steps").read_text(), "aniso steps lost their mode")


def test_steps():
    named = {"a01-trilinear-af1", "a02-trilinear-af16", "a03-nearestmiplinear-af1", "a04-nearestmiplinear-af16",
             "f99-never"} | V.NOT_COMPARED
    allshots = set()
    with tempfile.TemporaryDirectory() as t:
        for name, steps, driver, fsaa in V.RUNS:
            p = TOOLS / steps
            check(p.exists(), "%s: %s missing" % (name, steps))
            if not p.exists():
                continue
            r = subprocess.run([sys.executable, str(TOOLS / "steps2cfg.py"), str(p), t + "/c.cfg", t + "/n.txt"],
                               capture_output=True, text=True)
            check(r.returncode == 0, "steps2cfg.py refuses %s: %s" % (steps, r.stderr))
            allshots |= set(steps_shots(steps))
            check(driver in ("direct3d12", "vulkan") and fsaa in (0, 4), "%s: odd driver/fsaa" % name)
    check(named <= allshots, "the verdict names shots no steps file takes: %r" % (named - allshots))
    fault = (TOOLS / "sweep-d3d12-fault.steps").read_text()
    fatal = (TOOLS / "sweep-d3d12-fault-fatal.steps").read_text()
    check("cmd gpu_fault_inject 29" in fault and "cmd gpu_fault_inject 10" in fault, "fault steps lost 10/29")
    check("cmd gpu_fault_inject 30" in fatal and "REPORT-FAULT-SURVIVED" in fatal, "fatal steps lost 30")
    check("cmd developer 1" in fault, "the recovery print is a developer print; fault steps need developer 1")
    for a, b in V.PAIRS:
        check(a.endswith("-dx") and b == a[:-3] + "-vk", "pair %s/%s is not dx/vk" % (a, b))


def test_scripts():
    drive = (TOOLS / "wine-drive.sh").read_text()
    check('search --name " Error\\$"' in drive, "wine-drive.sh no longer looks for the error box")
    check("key Return" in drive, "wine-drive.sh no longer answers the error box")
    check('kill $WP' in drive, "wine-drive.sh leaves its error-box watcher running")
    check('echo "wine-drive: rc=$rc, shots' in drive, "wine-drive.sh's summary line moved")
    # the demo data: a nix store basedir is read-only, and any -game needs the
    # registered game (quakefs.c folds portals/ in), so data1 goes without it
    check(not re.search(r"cp -r (?!--no-preserve=mode)", drive), "wine-drive.sh copies keep read-only modes")
    check('[ "$GAME" != data1 ] && GAMEARG=(-game "$GAME")' in drive and '"${GAMEARG[@]}" +map' in drive
          and '-game "$GAME" +map' not in drive, "wine-drive.sh passes -game data1 (demo data refuses it)")
    qfs = (ROOT / "engine/h2shared/quakefs.c").read_text()
    check(re.search(r'i = COM_CheckParm \("-game"\);\s*if \(i && i < com_argc-1\)\s*check_portals = true;', qfs),
          "quakefs.c no longer folds portals/ in for any -game: GAMEARG's reason is gone")
    chk = (TOOLS / "wine-d3d12-check.sh").read_text()
    check("s/^wine-drive: rc=\\([0-9]*\\),.*/\\1/p" in chk, "wine-d3d12-check.sh no longer reads the engine's rc")
    check("refusing a hardware ICD" in chk, "wine-d3d12-check.sh takes a hardware ICD")
    check("wine_d3d12_verdict.py\" --runs" in chk, "wine-d3d12-check.sh no longer takes the run list")


test_png()
test_verdict()
test_engine_contract()
test_steps()
test_scripts()
for f in failures:
    print("FAIL: " + f)
print("test_wine_d3d12_check: %s" % ("FAIL (%d)" % len(failures) if failures else "OK"))
sys.exit(1 if failures else 0)
