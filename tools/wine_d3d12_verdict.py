#!/usr/bin/env python3
"""wine_d3d12_verdict.py -- the runs of tools/wine-d3d12-check.sh, and the
verdict on them: SDL_GPU's D3D12 driver against its Vulkan driver, both
under Wine on lavapipe (vkd3d underneath D3D12).

  wine_d3d12_verdict.py --runs     the run list, one "name steps driver fsaa"
                                   line each, for the shell script
  wine_d3d12_verdict.py <outdir>   judge <outdir>/<name>/ for every run;
                                   exit 0 on PASS, 1 on FAIL

The checks, per run (wine-drive.sh's <outdir>/<name>: rc, names.txt, shots/,
base/qconsole.log, engine.stdout, errorbox.txt):
  every run   the exit code the run should have (1 for fault-fatal, which
              ends in Sys_Error; 0 for the rest), SDL_GPU started on its
              driver, no "sampler create failed", no vkd3d "err:"
  drawn runs  every shot taken; gpu_unrouted's "0 routed calls the SDL_GPU
              backend did not handle"; every "N draws dropped" 0
  aniso-dx    a03 == a04 exactly: gl_texture_anisotropy 16 does nothing
              under GL_NEAREST_MIPMAP_LINEAR, because RG_AnisotropyNeedsTrilinear
              keeps anisotropy off a sampler that is not trilinear on D3D12
              (#634; SDL would otherwise make an undefined D3D12_FILTER); and
              a01 != a02: it does work under GL_LINEAR_MIPMAP_LINEAR
  dx vs vk    PSNR >= PSNR_MIN (default 50 dB) on every frame both drivers
              must draw alike.  Not aniso a04-a06: lavapipe's anisotropic
              path ignores a NEAREST filter, so Vulkan draws them as
              trilinear there while D3D12 keeps the nearest look
  fault       "recovered after 10 failed frames" and "... 29 ..." (one under
              RGF_FAIL_FRAMES), and no "-gpu failed"
  fault-fatal "direct3d12 failed 30 frames in a row", the -gpu failed
              message, the "Hexenwail Error" box answered, rc 1, and nothing
              after it ran (no f99 shot, no REPORT-FAULT-SURVIVED)

PNGs are read here (8-bit RGB / RGBA, the engine's screenshots) so the
verdict needs nothing but python3.
"""
import math
import os
import re
import struct
import sys
import zlib

# name, steps file (tools/), -gpudriver, -fsaa
RUNS = [
    ("aniso-dx", "sweep-d3d12-aniso.steps", "direct3d12", 0),
    ("aniso-vk", "sweep-d3d12-aniso.steps", "vulkan", 0),
    ("matrix0-dx", "sweep-d3d12-matrix.steps", "direct3d12", 0),
    ("matrix0-vk", "sweep-d3d12-matrix.steps", "vulkan", 0),
    ("matrix4-dx", "sweep-d3d12-matrix.steps", "direct3d12", 4),
    ("matrix4-vk", "sweep-d3d12-matrix.steps", "vulkan", 4),
    ("fault-dx", "sweep-d3d12-fault.steps", "direct3d12", 0),
    ("fault-fatal-dx", "sweep-d3d12-fault-fatal.steps", "direct3d12", 0),
]
# dx/vk pairs, and the frames lavapipe draws differently by design
PAIRS = [("aniso-dx", "aniso-vk"), ("matrix0-dx", "matrix0-vk"), ("matrix4-dx", "matrix4-vk")]
NOT_COMPARED = {"a04-nearestmiplinear-af16", "a05-linearmipnearest-af16", "a06-nearest-af16"}
FATAL_MSG = "-gpu failed: no swapchain texture: gpu_fault_inject; run without -gpu"


def read_png(path):
    """(width, height, channels, bytes) of an 8-bit non-interlaced RGB/RGBA PNG."""
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("%s: not a PNG" % path)
    i, idat, hdr = 8, [], None
    while i < len(data):
        n, kind = struct.unpack(">I4s", data[i:i + 8])
        body = data[i + 8:i + 8 + n]
        if kind == b"IHDR":
            hdr = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat.append(body)
        elif kind == b"IEND":
            break
        i += 12 + n
    w, h, depth, ctype, _, _, interlace = hdr
    if depth != 8 or ctype not in (2, 6) or interlace:
        raise ValueError("%s: only 8-bit RGB/RGBA, not interlaced" % path)
    bpp = 3 if ctype == 2 else 4
    raw = zlib.decompress(b"".join(idat))
    stride = w * bpp
    out = bytearray(h * stride)
    prev = bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        if f == 1:
            for x in range(bpp, stride):
                line[x] = (line[x] + line[x - bpp]) & 255
        elif f == 2:
            for x in range(stride):
                line[x] = (line[x] + prev[x]) & 255
        elif f == 3:
            for x in range(stride):
                left = line[x - bpp] if x >= bpp else 0
                line[x] = (line[x] + ((left + prev[x]) >> 1)) & 255
        elif f == 4:
            for x in range(stride):
                a = line[x - bpp] if x >= bpp else 0
                b = prev[x]
                c = prev[x - bpp] if x >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        elif f != 0:
            raise ValueError("%s: bad filter %d" % (path, f))
        out[y * stride:(y + 1) * stride] = line
        prev = line
    return w, h, bpp, bytes(out)


def psnr(a, b):
    """PSNR in dB over RGB; inf when identical, 0 when the sizes differ."""
    wa, ha, ca, pa = read_png(a)
    wb, hb, cb, pb = read_png(b)
    if (wa, ha) != (wb, hb):
        return 0.0
    if ca == cb == 3 and pa == pb:
        return math.inf
    se = n = 0
    for i in range(wa * ha):
        for k in range(3):
            d = pa[i * ca + k] - pb[i * cb + k]
            se += d * d
        n += 3
    return math.inf if se == 0 else 10 * math.log10(255 * 255 * n / se)


def read(path):
    try:
        with open(path, errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def judge_run(outdir, name, driver):
    """Failures (strings) for one run's own checks."""
    d = os.path.join(outdir, name)
    fails = []
    if not os.path.isdir(d):
        return ["%s: not run" % name]
    rc = read(os.path.join(d, "rc")).strip()
    want_rc = "1" if name == "fault-fatal-dx" else "0"
    if rc != want_rc:
        fails.append("%s: exit code %s, want %s" % (name, rc or "missing", want_rc))
    log = read(os.path.join(d, "base", "qconsole.log"))
    # the start-up line, not renderer_status: the fatal run never gets to that
    if "SDL_GPU: %s on " % driver not in log:
        fails.append("%s: SDL_GPU did not start on %s" % (name, driver))
    if "sampler create failed" in log:
        fails.append("%s: a sampler create failed" % name)
    for line in read(os.path.join(d, "engine.stdout")).splitlines():
        if re.match(r"vkd3d:[0-9a-f]+:err:", line):
            fails.append("%s: vkd3d error: %s" % (name, line.strip()))
            break
    names = [n for n in read(os.path.join(d, "names.txt")).split() if n]
    shots = set(os.listdir(os.path.join(d, "shots"))) if os.path.isdir(os.path.join(d, "shots")) else set()
    if name == "fault-fatal-dx":
        if "direct3d12 failed 30 frames in a row" not in log:
            fails.append("%s: no 30-frame failure line" % name)
        if FATAL_MSG not in log:
            fails.append("%s: no '%s'" % (name, FATAL_MSG))
        if "Hexenwail Error" not in read(os.path.join(d, "errorbox.txt")):
            fails.append("%s: no Hexenwail Error box was answered" % name)
        if "REPORT-FAULT-SURVIVED" in log or "f99-never.png" in shots:
            fails.append("%s: the run went on after the fatal fault" % name)
        return fails
    missing = [n for n in names if n + ".png" not in shots]
    if missing:
        fails.append("%s: shots missing: %s" % (name, " ".join(missing)))
    if "0 routed calls the SDL_GPU backend did not handle" not in log:
        fails.append("%s: gpu_unrouted reports routed calls the backend did not handle" % name)
    drops = [int(x) for x in re.findall(r"(\d+) draws dropped", log)]
    if not drops or any(drops):
        fails.append("%s: draws dropped %s" % (name, drops or "never reported"))
    if name == "fault-dx":
        for n in (10, 29):
            if "recovered after %d failed frames" % n not in log:
                fails.append("%s: no recovery after %d frames" % (name, n))
        if "-gpu failed" in log:
            fails.append("%s: a short fault ended the run" % name)
    if name == "aniso-dx" and not missing:
        s = lambda n: os.path.join(d, "shots", n + ".png")
        if psnr(s("a03-nearestmiplinear-af1"), s("a04-nearestmiplinear-af16")) != math.inf:
            fails.append("%s: anisotropy changed a GL_NEAREST_MIPMAP_LINEAR frame (the #634 guard)" % name)
        if psnr(s("a01-trilinear-af1"), s("a02-trilinear-af16")) == math.inf:
            fails.append("%s: anisotropy did nothing under GL_LINEAR_MIPMAP_LINEAR" % name)
    return fails


def judge(outdir, psnr_min):
    fails, rows = [], []
    for name, _, driver, _ in RUNS:
        fails += judge_run(outdir, name, driver)
    for dx, vk in PAIRS:
        names = [n for n in read(os.path.join(outdir, dx, "names.txt")).split() if n]
        for n in names:
            a = os.path.join(outdir, dx, "shots", n + ".png")
            b = os.path.join(outdir, vk, "shots", n + ".png")
            if not (os.path.exists(a) and os.path.exists(b)):
                continue
            v = psnr(a, b)
            judged = n not in NOT_COMPARED
            rows.append("%-12s %-28s %7s%s" % (dx[:-3], n, "inf" if v == math.inf else "%.1f" % v,
                                               "" if judged else "  (not judged: lavapipe)"))
            if judged and v < psnr_min:
                fails.append("%s/%s: D3D12 against Vulkan %.1f dB, under %g" % (dx, n, v, psnr_min))
    return fails, rows


def main(argv):
    if len(argv) == 2 and argv[1] == "--runs":
        for name, steps, driver, fsaa in RUNS:
            print(name, steps, driver, fsaa)
        return 0
    if len(argv) != 2:
        sys.stderr.write(__doc__.split("\n\n")[1] + "\n")
        return 2
    psnr_min = float(os.environ.get("PSNR_MIN", "50"))
    fails, rows = judge(argv[1], psnr_min)
    print("D3D12 against Vulkan, PSNR dB:")
    for r in rows:
        print("  " + r)
    for f in fails:
        print("FAIL " + f)
    print("wine-d3d12-check: %s" % ("FAIL (%d)" % len(fails) if fails else "PASS"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
