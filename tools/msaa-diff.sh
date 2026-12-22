#!/usr/bin/env bash
#
# msaa-diff.sh -- the checks for tools/sweep-msaa-gpu.steps: MSAA under -gpu
# against GL (#340 P6d).  See the steps file's header for how to take the
# runs: one at -fsaa 0 and one at -fsaa N, each side.
#
# Usage:
#   msaa-diff.sh <gl-0> <gpu-0> <gl-N> <gpu-N>
#
# Every frame is compared with the mini status bar's health masked
# (210x24+100+576 at 800x600; at any other size, the bottom 24 rows), and
# the graveyard's frames (01-05) with the wall torch's flame masked (it
# animates between runs too, measured), and
# the pools' frames (06-12) with the far room's gold pool masked too: it
# animates on GL's side between runs, paused or not (llvmpipe, measured: it
# alone puts ~2600 pixels in GL's gamma-1 edge set), and:
#
#   0. All four runs have every frame, all of one size.
#   1. At -fsaa N, -gpu against GL: PSNR >= PSNR_MIN on every frame but 08
#      (bloom: -gpu's differs from GL's on master already, printed) and 12
#      (gamma 1: GL's chain is off, so GL is aliased and -gpu is not,
#      printed).  11 (r_oit 1) and 15 (r_oit 2) are OIT under MSAA: GL's
#      composite is per sample, -gpu's composites the resolved targets
#      (P6e), and the two differ only at partly covered translucent edges.
#   2. The edges.  Each side's edge set is the pixels -fsaa N changes from
#      -fsaa 0; on every checked frame the -gpu set's size is within
#      EDGE_REL (10%) of GL's, or EDGE_ABS pixels, and PSNR between the two
#      -fsaa N frames over the union of the sets is >= EDGE_PSNR (40 dB).
#      Sample positions may differ between drivers; this is the gate where
#      they would show, not plain AE.
#   3. MSAA is there: 01's edge set has at least MIN_EDGE pixels on each
#      side.  A resolve declined, a chain not raised or a framebuffer gone
#      incomplete at -fsaa N all leave -fsaa 0's frame.
#   4. Frames that must be identical: at -fsaa N, 03 = 01 (Hi-Z skips) on
#      each side; at -fsaa 0, 02 = 01 on each side (A2C
#      does nothing on one sample).  05 against 04 (soft particles skip)
#      differs by the particles' motion between the shots alone: at most
#      EDGE_ABS pixels or twice what the same pair differs by at -fsaa 0.
#   5. Alpha to coverage: what 02 changes from 01 at -fsaa N, on -gpu
#      within EDGE_REL / EDGE_ABS of GL's, and either both or neither
#      change anything (GL's A2C acts only where a cut-out texel's alpha
#      lies between the discard and 1).
#   6. The -gpu run's qconsole.log at -fsaa N: between REPORT-MSAA-BEGIN and
#      -END, gpu_unrouted 0 calls and 0 kinds, then 1 kind after
#      vid_fsaamode 1; last frame 1 resolve and at least one multisampled
#      pass; and, in its engine.stdout (the layers' stderr), no "Validation
#      Error" and at least one warning, the proof the layers were loaded
#      (lavapipe's runs always carry SDL's 3D-image layerCount warning).
#   7. Gamma 1 (12), where nothing but MSAA raises a chain: on -gpu its
#      edge set is within EDGE_REL / EDGE_ABS of 06's (the same view at
#      gamma 0.9), as MSAA raises the chain itself (Q5); on GL it is empty,
#      GL's framebuffer 0 being single-sample.
#   8. OIT ran under -gpu MSAA (P6e; before it, -gpu refused OIT there and
#      drew sorted blending): the -gpu run's qconsole.log at -fsaa N says
#      "OIT framebuffer: ... Nx MSAA resolved for compositing", and its
#      renderer_status OIT line counts resolves > 0 and 0 declined.  Check 1
#      is the proof the composite reached the scene: without it the water
#      goes, and 11 and 15 fall far below PSNR_MIN against GL's.  What 11
#      and 15 change from 06 is printed, not checked: the pools view has one
#      translucent layer, where OIT equals sorted blending, so GL's 11 and
#      15 equal its 06 (measured), and -gpu's differ at partly covered
#      edges alone, where it composites the resolved pixel.
#
# Exit status is 1 if any check fails.  Requires ImageMagick and python3.
set -uo pipefail

[ $# -eq 4 ] || { sed -n '2,64p' "$0"; exit 2; }
command -v magick >/dev/null || { echo "msaa-diff: ImageMagick 'magick' not on PATH" >&2; exit 2; }
exec python3 -I - "$@" <<'PY'
import math, os, re, subprocess, sys

GL0, GPU0, GLN, GPUN = sys.argv[1:5]
PSNR_MIN = float(os.environ.get("PSNR_MIN", "40"))
EDGE_REL = float(os.environ.get("EDGE_REL", "0.10"))
EDGE_ABS = int(os.environ.get("EDGE_ABS", "300"))
EDGE_PSNR = float(os.environ.get("EDGE_PSNR", "40"))
MIN_EDGE = int(os.environ.get("MIN_EDGE", "2000"))
FRAMES = ("01-grave 02-grave-a2c 03-grave-hiz 04-part 05-part-soft 06-pools 07-pools-scale05 08-pools-bloom "
          "09-pools-hdr 10-pools-softemu2 11-pools-oit1 12-pools-gamma1 13-under-warp 14-mirror "
          "15-pools-oit2").split()
EDGE_FRAMES = [f for f in FRAMES if f[:2] not in ("03", "05", "08", "11", "12", "15")]
rc = 0
cache = {}


def report(name, ok, text):
    global rc
    print("%-34s %s (%s)" % (name, "OK   " if ok else "DIFF ", text))
    if not ok:
        rc = 1


def size(path):
    r = subprocess.run(["magick", "identify", "-format", "%wx%h", path], capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else None


def pixels(path):
    """The frame's RGB bytes with the health masked black."""
    if path in cache:
        return cache[path]
    w, h = W, H
    raw = bytearray(subprocess.run(["magick", path, "-alpha", "off", "-depth", "8", "rgb:-"],
                                   capture_output=True, check=True).stdout)
    rects = [HUD]
    if os.path.basename(path)[:2] in ("06", "07", "08", "09", "10", "11", "12", "15"):
        rects.append(POOL)
    if os.path.basename(path)[:2] in ("01", "02", "03", "04", "05"):
        rects.append(TORCH)
    for x0, y0, x1, y1 in rects:
        for y in range(y0, y1 + 1):
            raw[(y * w + x0) * 3:(y * w + x1 + 1) * 3] = bytes((x1 - x0 + 1) * 3)
    cache[path] = raw
    return raw


def changed(a, b):
    """The set of pixel indices where a and b differ in any channel."""
    pa, pb = pixels(a), pixels(b)
    if pa == pb:
        return set()
    return {i // 3 for i in range(0, len(pa), 3) if pa[i:i + 3] != pb[i:i + 3]}


def psnr(a, b, mask=None):
    pa, pb = pixels(a), pixels(b)
    if mask is None:
        idx, n = range(len(pa)), len(pa)
        se = sum((pa[i] - pb[i]) ** 2 for i in idx) if pa != pb else 0
    else:
        se, n = 0, 3 * len(mask)
        for p in mask:
            o = 3 * p
            se += (pa[o] - pb[o]) ** 2 + (pa[o + 1] - pb[o + 1]) ** 2 + (pa[o + 2] - pb[o + 2]) ** 2
    if n == 0 or se == 0:
        return float("inf")
    return 10 * math.log10(255.0 ** 2 / (se / n))


def near(a, b):
    return abs(a - b) <= max(EDGE_ABS, EDGE_REL * b)


def fmt(p):
    return "inf" if p == float("inf") else "%.1f" % p


# 0
first = os.path.join(GLN, FRAMES[0] + ".png")
SZ = size(first)
if not SZ:
    sys.exit("msaa-diff: no %s" % first)
W, H = map(int, SZ.split("x"))
HUD = (100, 576, 309, 599) if (W, H) == (800, 600) else (0, H - 24, W - 1, H - 1)
# the gold pool in the pools view, measured at 640x480 and scaled
POOL = (W * 170 // 640, H * 145 // 480, W * 360 // 640, H * 215 // 480)
# the wall torch's flame in the graveyard view (01-05), measured at 800x600 and
# scaled: it animates between runs, so the two sides catch it on different
# frames.  Unmasked it held 23 of the 24 pixels by which -gpu's 4x 01 differed
# from GL's, all inside the edge set -fsaa 4 adds, and alone pulled 01's and
# 02's edge PSNR to 36 dB (every other frame's edges: 55-59 dB).
TORCH = (W * 285 // 800, H * 220 // 600, W * 325 // 800, H * 270 // 600)
missing = False
for d in (GL0, GPU0, GLN, GPUN):
    for f in FRAMES:
        p = os.path.join(d, f + ".png")
        s = size(p) if os.path.isfile(p) else None
        if s != SZ:
            print("%-34s MISSING or size %s in %s" % (f, s, d))
            missing = True
if missing:
    sys.exit("msaa-diff: frames missing")


def F(d, f):
    return os.path.join(d, f + ".png")


# 1
for f in FRAMES:
    if f.startswith(("08", "12")):
        print("%-34s INFO  (PSNR %s dB, not checked: %s)" % (f, fmt(psnr(F(GLN, f), F(GPUN, f))),
              "bloom" if f.startswith("08") else "GL's chain off at gamma 1, GL aliased"))
        continue
    ref = F(GLN, f)
    p = psnr(ref, F(GPUN, f))
    report(f, p >= PSNR_MIN, "PSNR %s dB against GL's %s, min %g" % (fmt(p), os.path.basename(ref), PSNR_MIN))

# 2, 3
for f in EDGE_FRAMES:
    eg, ev = changed(F(GL0, f), F(GLN, f)), changed(F(GPU0, f), F(GPUN, f))
    report("edges px " + f[:2], near(len(ev), len(eg)), "GL %d, -gpu %d pixels" % (len(eg), len(ev)))
    u = eg | ev
    p = psnr(F(GLN, f), F(GPUN, f), sorted(u))
    report("edges PSNR " + f[:2], p >= EDGE_PSNR, "%s dB over %d pixels, min %g" % (fmt(p), len(u), EDGE_PSNR))
    if f.startswith("01"):
        for side, n in (("GL", len(eg)), ("-gpu", len(ev))):
            report("msaa there " + side, n >= MIN_EDGE, "01's edges %d pixels, min %d" % (n, MIN_EDGE))

# 4
for side, d in (("GL", GLN), ("-gpu", GPUN)):
    n = len(changed(F(d, "03-grave-hiz"), F(d, "01-grave")))
    report("same 03=01 " + side, n == 0, "%d pixels differ, want 0" % n)
    # the particles move between two shots even paused: as many pixels as
    # at -fsaa 0, where the two frames differ by that motion alone
    n = len(changed(F(d, "05-part-soft"), F(d, "04-part")))
    n0 = len(changed(F(GL0 if side == "GL" else GPU0, "05-part-soft"), F(GL0 if side == "GL" else GPU0, "04-part")))
    report("same 05=04 " + side, n <= max(EDGE_ABS, 2 * n0),
           "%d pixels differ; %d at -fsaa 0, the particles' motion; want <= max(%d, 2x)" % (n, n0, EDGE_ABS))
for side, d in (("GL", GL0), ("-gpu", GPU0)):
    n = len(changed(F(d, "02-grave-a2c"), F(d, "01-grave")))
    report("fsaa0 same 02=01 " + side, n == 0, "%d pixels differ, want 0 (A2C on one sample)" % n)

# 5
ag = len(changed(F(GLN, "01-grave"), F(GLN, "02-grave-a2c")))
av = len(changed(F(GPUN, "01-grave"), F(GPUN, "02-grave-a2c")))
report("a2c", near(av, ag) and (av > 0) == (ag > 0), "02 against 01: GL %d, -gpu %d pixels" % (ag, av))

# 6
log = os.path.join(GPUN, "qconsole.log")
text = open(log, errors="replace").read() if os.path.isfile(log) else ""
m = re.search(r"REPORT-MSAA-BEGIN(.*?)REPORT-MSAA-END", text, re.S)
blk = m.group(1) if m else ""
first, _, after = blk.partition("vid_fsaamode 1")
report("report block", bool(m), "REPORT-MSAA-BEGIN .. END in %s" % log)
report("gpu_unrouted 0", bool(re.search(r"gpu_unrouted: 0 calls into", first)) and
       bool(re.search(r"0 routed calls the SDL_GPU backend did not handle, 0 kinds", first)),
       "no GL call, no unhandled kind over the sweep")
mm = re.search(r"last frame: (\d+) passes into a multisampled target, (\d+) resolves", first)
report("resolves", bool(mm) and int(mm.group(1)) >= 1 and int(mm.group(2)) == 1,
       "last frame %s multisampled passes, %s resolves; want >= 1 and 1"
       % ((mm.group(1), mm.group(2)) if mm else ("?", "?")))
report("vid_fsaamode noted", bool(re.search(r"did not handle, 1 kinds", after)) and "vid_fsaamode" in after,
       "exactly one kind, vid_fsaamode's, after vid_fsaamode 1")
# The layers write to stderr, which headless-drive.sh keeps as engine.stdout.
out = os.path.join(GPUN, "engine.stdout")
otext = open(out, errors="replace").read() if os.path.isfile(out) else ""
nv = otext.count("Validation Error") + text.count("Validation Error")
nw = otext.count("Validation Warning") + otext.count("Validation Performance Warning")
report("validation", nv == 0 and (nw > 0 or os.environ.get("NO_LAYER_CHECK")),
       "%d validation errors, %d warnings in %s (a warning is the proof the layers ran; "
       "NO_LAYER_CHECK=1 where none is expected)" % (nv, nw, out))

# 7
e12 = changed(F(GPU0, "12-pools-gamma1"), F(GPUN, "12-pools-gamma1"))
e06 = changed(F(GPU0, "06-pools"), F(GPUN, "06-pools"))
report("gamma 1 -gpu", near(len(e12), len(e06)) and len(e12) > 0,
       "12's edges %d pixels, 06's %d: MSAA raises the chain" % (len(e12), len(e06)))
g12 = changed(F(GL0, "12-pools-gamma1"), F(GLN, "12-pools-gamma1"))
report("gamma 1 GL", len(g12) == 0, "12's edges %d pixels, want 0: GL's chain off, framebuffer 0 one sample"
       % len(g12))

# 8
report("oit msaa ready", bool(re.search(r"OIT framebuffer: \d+x\d+, \d+x MSAA resolved for compositing", text)),
       "the -gpu run made the resolved OIT targets (%s)" % log)
mo = re.search(r"SDL_GPU OIT under \d+x MSAA: targets resolved for the composite \((\d+) resolves, (\d+) declined",
               text)
report("oit msaa resolves", bool(mo) and int(mo.group(1)) > 0 and int(mo.group(2)) == 0,
       "%s resolves, %s declined; want > 0 and 0" % ((mo.group(1), mo.group(2)) if mo else ("?", "?")))
for f in ("11-pools-oit1", "15-pools-oit2"):
    print("%-34s INFO  (against 06: GL %d, -gpu %d pixels; one translucent layer, OIT = sorted but at "
          "-gpu's partly covered edges)" % ("oit " + f[:2], len(changed(F(GLN, f), F(GLN, "06-pools"))),
                                            len(changed(F(GPUN, f), F(GPUN, "06-pools")))))

print("msaa-diff: all checks pass" if rc == 0 else "msaa-diff: DIFFERENCES FOUND")
sys.exit(rc)
PY
