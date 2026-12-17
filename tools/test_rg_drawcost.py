#!/usr/bin/env python3
"""The SDL_GPU per-draw cost cuts keep every draw's bindings exact (#340).

Three cuts in the backend, each a place a brush-heavy map paid thousands of
times a frame:

  * RGF_SamplerSpan (rg_frame.c), lifted and run: the replay binds only the
    span of sampler slots that differ from what the render pass already has.
    Checked: the first draw of a pass binds every slot; an identical draw
    binds none; one changed slot binds that slot alone; two changed slots
    bind the span between them; a texture and a sampler change each count;
    a longer draw binds its new tail; and what is "bound" afterwards is
    always exactly the draw's slots, so no later draw can skip a bind it
    needed.
  * rgdraw_t (rg_frame.c): a new record clears only up to RGD_ZERO_END.
    Checked from the struct text: every scalar -- counts, offsets, the
    viewport, scissor and stencil reference -- lies before the first array,
    every array after it, and RGD_ZERO_END is that first array's offset, so
    nothing a draw reads unwritten is left uncleared.
  * RG_PipelineFor (rg_pipeline.c): the last key's fast path compares the
    whole key and is cleared wherever the cache is (init and shutdown).

Stock python3 and a C compiler (cc / gcc / clang); extended.yml.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FRAME = ROOT / "engine/h2shared/rg_frame.c"
PIPE = ROOT / "engine/h2shared/rg_pipeline.c"

HARNESS = r'''
#include <stdio.h>
#include <string.h>
typedef struct { void *texture, *sampler; } SDL_GPUTextureSamplerBinding;
#define N 16
static int failures;
#define CHECK(c, what) do { if (!(c)) { printf ("FAIL line %d: %s\n", __LINE__, what); failures++; } } while (0)
%(span)s

static char t[8], s[8];
static void set (SDL_GPUTextureSamplerBinding *b, int k, int tex, int smp) { b[k].texture = &t[tex]; b[k].sampler = &s[smp]; }

/* the bound array must equal the draw's slots after every call */
static int same (const SDL_GPUTextureSamplerBinding *a, const SDL_GPUTextureSamplerBinding *b, int n)
{
	return !memcmp (a, b, n * sizeof(*a));
}

int main (void)
{
	SDL_GPUTextureSamplerBinding have[N], d[N];
	int first, n;

	memset (have, 0, sizeof(have));
	set (d, 0, 1, 1); set (d, 1, 2, 1); set (d, 2, 3, 2); set (d, 3, 4, 1);
	n = RGF_SamplerSpan (d, 4, have, &first);
	CHECK (n == 4 && first == 0 && same (have, d, 4), "the first draw of a pass binds every slot");
	n = RGF_SamplerSpan (d, 4, have, &first);
	CHECK (n == 0, "an identical draw binds nothing");
	set (d, 2, 5, 2);
	n = RGF_SamplerSpan (d, 4, have, &first);
	CHECK (n == 1 && first == 2 && same (have, d, 4), "one changed texture binds that slot alone");
	set (d, 0, 1, 3); set (d, 3, 6, 1);
	n = RGF_SamplerSpan (d, 4, have, &first);
	CHECK (n == 4 && first == 0 && same (have, d, 4), "a sampler change counts, and two changes bind the span between");
	set (d, 4, 7, 1); set (d, 5, 7, 2);
	n = RGF_SamplerSpan (d, 6, have, &first);
	CHECK (n == 2 && first == 4 && same (have, d, 6), "a longer draw binds its new tail");
	n = RGF_SamplerSpan (d, 3, have, &first);
	CHECK (n == 0, "a shorter draw with the same leading slots binds nothing");
	set (d, 1, 2, 2);
	n = RGF_SamplerSpan (d, 2, have, &first);
	CHECK (n == 1 && first == 1 && same (have, d, 2), "a shorter draw that differs binds its own changed slot");
	n = RGF_SamplerSpan (d, 0, have, &first);
	CHECK (n == 0, "a draw with no samplers binds nothing");
	if (failures)
		return 1;
	puts ("ok");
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


def main():
    errors = []
    frame = FRAME.read_text()
    pipe = PIPE.read_text()

    # 1. the span, run
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    try:
        span = function(frame, r"^static int RGF_SamplerSpan \(", "RGF_SamplerSpan")
    except AssertionError as e:
        sys.exit("FAIL: %s in rg_frame.c" % e)
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / "h.c"
        c.write_text(HARNESS.replace("%(span)s", span))
        exe = Path(td) / "h"
        r = subprocess.run([cc, "-std=gnu99", "-Wall", "-o", str(exe), str(c)], capture_output=True, text=True)
        if r.returncode:
            errors.append("RGF_SamplerSpan does not build alone:\n" + r.stderr[-2000:])
        else:
            r = subprocess.run([str(exe)], capture_output=True, text=True)
            if r.returncode:
                errors.append("RGF_SamplerSpan binds the wrong slots:\n" + r.stdout[-2000:])

    # 2. the draw record's layout
    m = re.search(r"typedef struct \{([^{}]*)\} rgdraw_t;", frame)
    if not m:
        errors.append("rg_frame.c: no rgdraw_t")
    else:
        body = re.sub(r"/\*.*?\*/", "", m.group(1), flags=re.S)
        fields = []
        for decl in body.split(";"):
            decl = decl.strip()
            if not decl:
                continue
            for name in re.findall(r"\*?\s*(\w+)\s*(\[[^\]]*\])?\s*(?:,|$)", decl.split(None, 1)[1] if " " in decl else decl):
                fields.append((name[0], bool(name[1])))
        first_array = next((i for i, (_, arr) in enumerate(fields) if arr), None)
        if first_array is None:
            errors.append("rgdraw_t has no arrays to leave uncleared")
        else:
            late_scalars = [n for n, arr in fields[first_array:] if not arr]
            if late_scalars:
                errors.append("rgdraw_t: scalar field(s) %s lie after the first array, past RGD_ZERO_END, so a new "
                              "record leaves them as the last draw left them" % ", ".join(late_scalars))
            want = fields[first_array][0]
            if not re.search(r"#define RGD_ZERO_END\s+offsetof \(rgdraw_t, %s\)" % want, frame):
                errors.append("rg_frame.c: RGD_ZERO_END must be offsetof (rgdraw_t, %s), the first array" % want)
    if "memset (d, 0, RGD_ZERO_END);" not in frame:
        errors.append("rg_frame.c: RGF_BeginDraw must clear a new record up to RGD_ZERO_END")
    if re.search(r"memset \(d, 0, sizeof\s*\(\s*\*d\s*\)\)", frame):
        errors.append("rg_frame.c: a draw record is cleared whole again")

    # 3. the pipeline fast path
    pf = function(pipe, r"^SDL_GPUGraphicsPipeline \*RG_PipelineFor \(", "RG_PipelineFor")
    if not re.search(r"if \(rg_last_pipe && !memcmp \(&rg_last_key, &k, sizeof\(k\)\)\)\s*return rg_last_pipe->pipe;", pf):
        errors.append("rg_pipeline.c: RG_PipelineFor's fast path must compare the whole key")
    for fn in ("RG_Pipeline_Init", "RG_Pipeline_Shutdown"):
        b = function(pipe, r"^void %s \(void\)" % fn, fn)
        if "rg_last_pipe = NULL;" not in b:
            errors.append("rg_pipeline.c: %s must clear the fast path with the cache" % fn)

    if errors:
        sys.exit("FAIL: " + "\nFAIL: ".join(errors))
    print("PASS the SDL_GPU per-draw cuts keep bindings exact: the sampler span binds only changed slots and "
          "tracks the pass exactly, a draw record clears every scalar, the pipeline fast path compares the "
          "whole key and is cleared with the cache (#340)")


if __name__ == "__main__":
    main()
