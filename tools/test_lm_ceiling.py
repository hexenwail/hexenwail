#!/usr/bin/env python3
"""A coloured light sum meets the lightmap ceiling without changing colour (GitHub #1310).

Storm over Thyrion's wall torches are two flame models, so two dlights
(0.8 0.4 0.1 each), on walls its .lit files already light orange.  Red reached
the lightmap's 255 first, and clipping each channel on its own meant the rest
of the torch landed on green and blue only: the pool around every such torch
went yellow, and on grey stone yellow-green, at r_softemu 0 and, through the
palette, at r_softemu 3.  Now a sum past the ceiling is scaled down as a whole
(engine/h2shared/lm_ceiling.h).

LM_CeilLuxel is compiled out of the header as written and run on:

  under     a sum at or under the ceiling is stored exactly as before, for
            every shift R_BuildLightMap uses (7, 8)
  white     equal channels past the ceiling store 255 255 255, as the clip did,
            so white lights and monochrome lightmaps look exactly as before
  peak      past the ceiling the largest channel stores 255, whichever it is
  ratio     the others keep their ratio to it, to within rounding, so the hue
            of the light does not move (checked over 20000 seeded sums)
  torch     the reported case: an orange-lit luxel (225 167 94 at shift 8)
            plus two torch dlights stays as orange as the sum, where the clip
            made it yellow
  big       a sum near the top of blocklightscolor's range does not overflow

The three places the rule lives are pinned: R_BuildLightMap's coloured store
goes through LM_CeilLuxel, ClusteredDlightMat (world_dlight.inc) and LMStyles
(lmstyles.inc) divide by the peak channel instead of min(..., 1.0).
tools/test_rtmaterial.py runs the shader side against its oracle.

Then every mutant in MUTANTS must fail.

    python3 tools/test_lm_ceiling.py
"""
import colorsys
import os
from pathlib import Path
import random
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HEADER = "engine/h2shared/lm_ceiling.h"
RSURF = "engine/hexen2/gl_rsurf.c"
DLIGHT = "engine/shaders/world_dlight.inc"
STYLES = "engine/shaders/lmstyles.inc"

DRIVER = r"""
#include <stdio.h>
#include "lm_ceiling.h"
int main (void)
{
	unsigned int bl[3];
	int shift;
	unsigned char out[3];
	while (scanf ("%u %u %u %d", &bl[0], &bl[1], &bl[2], &shift) == 4)
	{
		LM_CeilLuxel (bl, shift, out);
		printf ("%u %u %u\n", out[0], out[1], out[2]);
	}
	return 0;
}
"""

# A mutant replaces `old` (which must occur exactly once) with `new`.
MUTANTS = [
    (HEADER, "per-channel clip (the bug)",
     "\tif (peak > 255)\n\t{",
     "\tif (c0 > 255) c0 = 255;\n\tif (c1 > 255) c1 = 255;\n\tif (c2 > 255) c2 = 255;\n\tif (0)\n\t{"),
    (HEADER, "scales under the ceiling too", "\tif (peak > 255)\n", "\tif (peak > 0)\n"),
    (HEADER, "peak ignores blue", "\tif (c2 > peak)\n\t\tpeak = c2;\n", ""),
    (HEADER, "peak ignores green", "\tif (c1 > peak)\n\t\tpeak = c1;\n", ""),
    (HEADER, "no rounding", "(c1 * 255u + peak / 2) * inv", "(c1 * 255u) * inv"),
    (HEADER, "32-bit product overflows",
     "(unsigned int)(((unsigned long long)c0 * 255u + peak / 2) / peak)",
     "(unsigned int)((c0 * 255u + peak / 2) / peak)"),
    (HEADER, "ceiling one short", "(c2 * 255u + peak / 2) * inv", "(c2 * 254u + peak / 2) * inv"),
    (HEADER, "reciprocal rounded down", "0xffffffffu / peak + 1u", "0xffffffffu / peak"),
    (HEADER, "shift ignored", "unsigned int\tc0 = bl[0] >> shift;", "unsigned int\tc0 = bl[0] >> 7;"),
    (RSURF, "store bypasses the helper", "\t\t\t\t\tLM_CeilLuxel (blcr, lmshift, dest);\n",
     "\t\t\t\t\tdest[0] = blcr[0] >> lmshift > 255 ? 255 : blcr[0] >> lmshift;\n"
     "\t\t\t\t\tdest[1] = blcr[1] >> lmshift > 255 ? 255 : blcr[1] >> lmshift;\n"
     "\t\t\t\t\tdest[2] = blcr[2] >> lmshift > 255 ? 255 : blcr[2] >> lmshift;\n"),
    (DLIGHT, "world clip per channel", "    return lm / peak;", "    return min(lm, vec3(1.0));"),
    (STYLES, "styles clip per channel",
     "    return vec4(l / max(1.0, max(l.r, max(l.g, l.b))), 1.0);",
     "    return vec4(min(l, vec3(1.0)), 1.0);"),
]


class Fail(Exception):
    pass


def hue(c):
    h, s, v = colorsys.rgb_to_hsv(*(x / 255.0 for x in c))
    return h * 360.0, s


def check_pins(texts):
    store = texts[RSURF]
    i = store.find("if (gl_coloredlight.integer)", store.find("static void R_BuildLightMap"))
    if i < 0:
        raise Fail("gl_rsurf.c: no coloured store in R_BuildLightMap")
    branch = store[i:store.find("else", i)]
    if "LM_CeilLuxel (blcr, lmshift, dest);" not in branch or "> 255" in branch:
        raise Fail("gl_rsurf.c: the coloured lightmap store must go through LM_CeilLuxel")
    if '#include "lm_ceiling.h"' not in store:
        raise Fail("gl_rsurf.c: must include lm_ceiling.h")
    dl = texts[DLIGHT]
    tail = dl[dl.find("vec3 ClusteredDlightMat("):dl.find("RtMaterial RtMaterialAt(")]
    for need in ("float peak = max(1.0, max(lm.r, max(lm.g, lm.b)));", "spec /= peak;", "return lm / peak;"):
        if need not in tail:
            raise Fail("world_dlight.inc: ClusteredDlightMat must end with `%s`" % need)
    if "min(lm, vec3(1.0))" in tail:
        raise Fail("world_dlight.inc: ClusteredDlightMat still clips per channel")
    st = texts[STYLES]
    if ("    l *= u_lmstyles.y;\n    return vec4(l / max(1.0, max(l.r, max(l.g, l.b))), 1.0);\n" not in st
            or "min(l" in st):
        raise Fail("lmstyles.inc: LMStyles must scale the sum under 1 as a whole")


def build(cc, td, header_text):
    inc = os.path.join(td, "inc")
    os.makedirs(inc, exist_ok=True)
    Path(inc, "lm_ceiling.h").write_text(header_text)
    src = os.path.join(td, "drv.c")
    Path(src).write_text(DRIVER)
    exe = os.path.join(td, "drv")
    r = subprocess.run([cc, "-std=c99", "-O1", "-Wall", "-Werror", "-I", inc, src, "-o", exe],
                       capture_output=True, text=True)
    if r.returncode:
        raise Fail("compile: " + r.stderr.strip()[:400])
    return exe


def run(exe, cases):
    data = "".join("%d %d %d %d\n" % c for c in cases)
    r = subprocess.run([exe], input=data, capture_output=True, text=True, timeout=60)
    if r.returncode:
        raise Fail("driver exited %d" % r.returncode)
    out = [tuple(int(x) for x in line.split()) for line in r.stdout.splitlines()]
    if len(out) != len(cases):
        raise Fail("driver answered %d of %d" % (len(out), len(cases)))
    return out


def check_run(exe):
    rng = random.Random(1310)
    cases, kinds = [], []

    def add(kind, c):
        cases.append(c)
        kinds.append(kind)

    for shift in (7, 8):
        for _ in range(3000):   # under: every channel <= 255 after the shift
            add("under", tuple(rng.randrange(0, 256 << shift) for _ in range(3)) + (shift,))
        for v in (256, 300, 1000, 65535):
            add("white", (v << shift, v << shift, v << shift, shift))
        for _ in range(10000):  # past: at least one channel over
            c = [rng.randrange(0, 1200) for _ in range(3)]
            c[rng.randrange(3)] = rng.randrange(256, 4000)
            add("past", tuple((x << shift) + rng.randrange(1 << shift) for x in c) + (shift,))
    # the reported case: 225 167 94 at shift 8, plus two dlights of
    # 0.8 0.4 0.1 at 48 lightmap units of brightness each
    torch = tuple(int((b + 2 * 48 * k) * 256) for b, k in zip((225, 167, 94), (0.8, 0.4, 0.1)))
    add("torch", torch + (8,))
    big = 0xFFFFFFFF
    add("big", (big, big // 2, big // 4, 7))
    for peak in (256, 4095, 4096, 4097, 0x1FFFFFF):
        for channel in range(3):
            rgb = [peak // 2, peak // 3, peak - 1]
            rgb[channel] = peak
            add("wide boundary", tuple(x << 7 for x in rgb) + (7,))

    out = run(exe, cases)
    for (b0, b1, b2, shift), kind, got in zip(cases, kinds, out):
        c = (b0 >> shift, b1 >> shift, b2 >> shift)
        peak = max(c)
        if peak <= 255:
            if got != c:
                raise Fail("%s: %s >> %d stored %s, want it unchanged %s" % (kind, (b0, b1, b2), shift, got, c))
            continue
        want = tuple((x * 255 + peak // 2) // peak for x in c)
        if got != want:
            raise Fail("%s: %s >> %d = %s stored %s, want %s scaled as a whole"
                       % (kind, (b0, b1, b2), shift, c, got, want))
        if max(got) != 255 or got[c.index(peak)] != 255:
            raise Fail("%s: %s stored %s, the largest channel must land on 255" % (kind, c, got))
        for x, g in zip(c, got):
            if abs(g - x * 255.0 / peak) > 0.5:
                raise Fail("%s: %s stored %s, ratio to the peak lost" % (kind, c, got))
        if kind == "torch":
            clip = tuple(min(x, 255) for x in c)
            hs, _ = hue(c)
            hg, _ = hue(got)
            hc, _ = hue(clip)
            if abs(hg - hs) > 1.0:
                raise Fail("torch: the stored light's hue %.1f moved from the sum's %.1f" % (hg, hs))
            if hc - hs < 5.0:
                raise Fail("torch: the case no longer reproduces #1310 (clip hue %.1f, sum %.1f)" % (hc, hs))


def check_all(cc, td, texts):
    check_pins(texts)
    check_run(build(cc, td, texts[HEADER]))


def main():
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: needs a C compiler")
    texts = {rel: (ROOT / rel).read_text() for rel in (HEADER, RSURF, DLIGHT, STYLES)}
    with tempfile.TemporaryDirectory() as td:
        try:
            check_all(cc, td, texts)
        except Fail as e:
            sys.exit("FAIL: %s" % e)
        caught = 0
        for rel, name, old, new in MUTANTS:
            n = texts[rel].count(old)
            if n != 1:
                sys.exit("FAIL: mutant %r: anchor found %d times in %s, want 1" % (name, n, rel))
            mt = dict(texts)
            mt[rel] = texts[rel].replace(old, new)
            try:
                check_all(cc, os.path.join(td, "m%d" % caught), mt)
            except Fail:
                caught += 1
                continue
            sys.exit("FAIL: mutant %r survived" % name)
    print("PASS lightmap ceiling (#1310): LM_CeilLuxel scales a sum past 255 as a whole, "
          "keeps everything under it, the three stores are pinned; %d mutants caught" % caught)


if __name__ == "__main__":
    main()
