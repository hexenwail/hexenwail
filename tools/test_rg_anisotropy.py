#!/usr/bin/env python3
"""gl_texture_anisotropy reaches the SDL_GPU sampler, capped at what every
backend accepts.

Under -gpu, GL_Init_NullGL set gl_max_anisotropy to 1 and left
gl_renderer_caps.anisotropy cleared, so Draw_Anisotropy_f clamped
`gl_texture_anisotropy 16` back to 1, renderer_status said anisotropy=no,
the Options row was hidden and the presets that set the cvar to
gl_max_anisotropy did nothing, though rg_resource.c already built
anisotropic samplers.  SDL 3.4 has no query for the limit, so
RG_MaxAnisotropy (rg_device.c) returns 16, the limit every backend
guarantees on any device SDL creates: Vulkan's samplerAnisotropy, which SDL
requires, brings maxSamplerAnisotropy >= 16; D3D12 and Metal take 1 to 16.
SDL passes the value to vkCreateSampler unclamped, so it must never be
above that.  Raising the cap makes reachable a D3D12 encoding SDL gets
wrong: it ORs the anisotropic bit into a point filter, which is no
D3D12_FILTER, so there anisotropy is enabled for trilinear samplers only.

Checked, stock python3 plus a C compiler (extended.yml):

  * GL_Init_NullGL sets gl_renderer_caps.anisotropy and takes
    gl_max_anisotropy from RG_MaxAnisotropy (), both after its caps memset,
    with no other write of the cap; the GL arm still asks the driver for
    GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT;
  * RG_TexParameter stores GL_TEXTURE_MAX_ANISOTROPY_EXT in t->anisotropy
    and drops the cached sampler, RGT_Sampler copies it to max_anisotropy,
    and RGT_SamplerFor keys its cache on the whole create info, so a cvar
    change at the console builds a new sampler;
  * RG_MaxAnisotropy, RG_AnisotropyNeedsTrilinear, Draw_Anisotropy_f and
    RGT_Sampler's anisotropy block, lifted and run: the cap is 16 for every
    driver name; the cvar clamps to [1, cap]; anisotropy is enabled for
    every mip sampler above 1x on vulkan and metal and, on direct3d12, only
    when min, mag and mip are all LINEAR; never for a non-mip sampler.

    test_rg_anisotropy.py            check, exit 1 on any failure
    test_rg_anisotropy.py --root D   check the tree at D
"""

from pathlib import Path
import argparse
import os
import re
import subprocess
import sys
import tempfile


def strip_comments(text):
    def blank(match):
        return re.sub(r"[^\n]", " ", match.group(0))
    return re.sub(r"/\*.*?\*/|//[^\n]*", blank, text, flags=re.S)


def braced(text, start, what):
    brace = text.find("{", start)
    if brace < 0:
        raise AssertionError(f"cannot find the body of {what}")
    depth, end = 1, brace + 1
    while depth:
        if end >= len(text):
            raise AssertionError(f"unbalanced braces in {what}")
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def function(text, head_rx, what):
    m = re.search(head_rx, text, flags=re.M)
    if not m:
        raise AssertionError(f"cannot find {what}")
    return braced(text, m.start(), what)


HARNESS = r"""
#include <stdio.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
typedef enum { SDL_GPU_FILTER_NEAREST, SDL_GPU_FILTER_LINEAR } SDL_GPUFilter;
typedef enum { SDL_GPU_SAMPLERMIPMAPMODE_NEAREST, SDL_GPU_SAMPLERMIPMAPMODE_LINEAR } SDL_GPUSamplerMipmapMode;
typedef struct {
	SDL_GPUFilter min_filter, mag_filter;
	SDL_GPUSamplerMipmapMode mipmap_mode;
	float max_anisotropy;
	int enable_anisotropy;
} SDL_GPUSamplerCreateInfo;
typedef struct { float anisotropy; } rgtex_t;
typedef struct { const char *string; float value; } cvar_t;

static const char *driver;
static const char *RG_DriverName (void) { return driver; }

static float gl_max_anisotropy;
static int touched;
static void Draw_TouchMipmapFilterModes (void) { touched++; }
static void Cvar_SetQuick (cvar_t *var, const char *s) { sscanf (s, "%%f", &var->value); }
static void Cvar_SetValueQuick (cvar_t *var, float v) { var->value = v; }

%(funcs)s

static void sampler_block (rgtex_t *t, int mip, SDL_GPUSamplerCreateInfo *pinfo)
{
	SDL_GPUSamplerCreateInfo info = *pinfo;
%(block)s
	*pinfo = info;
}

static int fails;
#define FAIL(...) do { printf ("FAIL "); printf (__VA_ARGS__); printf ("\n"); fails++; } while (0)

int main (void)
{
	static const char *drivers[] = { "vulkan", "metal", "direct3d12", "none" };
	static const float levels[] = { 1.0f, 2.0f, 4.0f, 16.0f };
	int d, mn, mg, mm, mip, l;

	for (d = 0; d < 4; d++)
	{
		driver = drivers[d];
		if (RG_MaxAnisotropy () != 16.0f)
			FAIL ("RG_MaxAnisotropy on %%s is %%g, want 16", driver, RG_MaxAnisotropy ());
		for (mn = 0; mn < 2; mn++) for (mg = 0; mg < 2; mg++) for (mm = 0; mm < 2; mm++)
		for (mip = 0; mip < 2; mip++) for (l = 0; l < 4; l++)
		{
			SDL_GPUSamplerCreateInfo info;
			rgtex_t t;
			int trilinear = mn && mg && mm, want;

			memset (&info, 0, sizeof info);
			info.min_filter = mn; info.mag_filter = mg; info.mipmap_mode = mm;
			t.anisotropy = levels[l];
			sampler_block (&t, mip, &info);
			want = mip && levels[l] > 1.0f && (d != 2 || trilinear);
			if (info.enable_anisotropy != want)
				FAIL ("%%s min=%%d mag=%%d mip_mode=%%d mip=%%d %%gx: enable_anisotropy %%d, want %%d",
				      driver, mn, mg, mm, mip, levels[l], info.enable_anisotropy, want);
			if (want && info.max_anisotropy != levels[l])
				FAIL ("%%s %%gx: max_anisotropy %%g", driver, levels[l], info.max_anisotropy);
		}
	}

	{
		static const struct { float in, out; int touch; } c[] = {
			{ 0.0f, 1.0f, 0 }, { -3.0f, 1.0f, 0 }, { 1.0f, 1.0f, 1 }, { 8.0f, 8.0f, 1 },
			{ 16.0f, 16.0f, 1 }, { 32.0f, 16.0f, 0 },
		};
		int i;

		gl_max_anisotropy = RG_MaxAnisotropy ();
		for (i = 0; i < (int) (sizeof c / sizeof c[0]); i++)
		{
			cvar_t v = { "", c[i].in };
			touched = 0;
			Draw_Anisotropy_f (&v);
			if (v.value != c[i].out || (touched != 0) != c[i].touch)
				FAIL ("gl_texture_anisotropy %%g under -gpu: %%g (re-applied %%d), want %%g (%%d)",
				      c[i].in, v.value, touched, c[i].out, c[i].touch);
		}
	}
	if (!fails)
		printf ("ok\n");
	return fails != 0;
}
"""


def run_lifted(root, failures):
    dev = strip_comments((root / "engine/h2shared/rg_device.c").read_text())
    res = strip_comments((root / "engine/h2shared/rg_resource.c").read_text())
    draw = strip_comments((root / "engine/h2shared/gl_draw.c").read_text())
    try:
        cap = function(dev, r"^float RG_MaxAnisotropy \(void\)\s*\{", "RG_MaxAnisotropy in rg_device.c")
        tri = function(dev, r"^qboolean RG_AnisotropyNeedsTrilinear \(void\)\s*\{",
                       "RG_AnisotropyNeedsTrilinear in rg_device.c")
        clamp = function(draw, r"^static void Draw_Anisotropy_f \(cvar_t \*var\)\s*\{",
                         "Draw_Anisotropy_f in gl_draw.c")
        smp = function(res, r"^static SDL_GPUSampler \*RGT_Sampler \(rgtex_t \*t\)\s*\{", "RGT_Sampler")
    except AssertionError as err:
        failures.append(str(err))
        return
    m = re.search(r"\bif\s*\(\s*mip\s*&&\s*t->anisotropy\b", smp)
    if not m:
        failures.append("RGT_Sampler has no `if (mip && t->anisotropy ...)` block to lift")
        return
    block = braced(smp, m.start(), "RGT_Sampler's anisotropy block")
    # The anisotropy decision must come after the depth demotion rewrites
    # the filters, so it sees the filters the sampler is built with.
    demote = smp.find("info.min_filter = info.mag_filter = SDL_GPU_FILTER_NEAREST")
    if demote < 0 or demote > m.start():
        failures.append("RGT_Sampler must decide anisotropy after the depth NEAREST demotion")

    src = HARNESS % {"funcs": cap + "\n" + tri + "\n" + clamp, "block": block}
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / "h.c"
        exe = Path(td) / "h"
        c.write_text(src)
        cc = os.environ.get("CC", "cc")
        r = subprocess.run([cc, "-std=gnu99", "-w", "-o", str(exe), str(c)],
                           capture_output=True, text=True)
        if r.returncode:
            failures.append("lifted anisotropy code does not compile:\n" + r.stderr)
            return
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode:
            failures.append("lifted anisotropy code:\n" + r.stdout)


def check_plumbing(root, failures):
    vid = strip_comments((root / "engine/h2shared/gl_vidsdl.c").read_text())
    res = strip_comments((root / "engine/h2shared/rg_resource.c").read_text())
    try:
        null = function(vid, r"^static void GL_Init_NullGL \(void\)\s*\{", "GL_Init_NullGL")
        init = function(vid, r"^static void GL_Init \(void\)\s*\{", "GL_Init")
        tp = function(res, r"^void RG_TexParameter \(GLenum target, GLuint tex, GLenum pname, "
                           r"GLint ivalue, GLfloat fvalue\)\s*\{", "RG_TexParameter")
        smp = function(res, r"^static SDL_GPUSampler \*RGT_Sampler \(rgtex_t \*t\)\s*\{", "RGT_Sampler")
        lookup = function(res, r"^static SDL_GPUSampler \*RGT_SamplerFor \(", "RGT_SamplerFor")
    except AssertionError as err:
        failures.append(str(err))
        return

    wipe = null.find("memset (&gl_renderer_caps")
    caps = re.search(r"gl_renderer_caps\.anisotropy\s*=\s*true\s*;", null)
    if not caps:
        failures.append("GL_Init_NullGL must set gl_renderer_caps.anisotropy = true, or "
                        "renderer_status says anisotropy=no and menu.c hides the row")
    elif wipe < 0 or caps.start() < wipe:
        failures.append("GL_Init_NullGL sets gl_renderer_caps.anisotropy before the caps memset")
    writes = re.findall(r"\bgl_max_anisotropy\s*=\s*([^;=][^;]*);", null)
    if writes != ["RG_MaxAnisotropy ()"]:
        failures.append("GL_Init_NullGL must write gl_max_anisotropy exactly once, from "
                        "RG_MaxAnisotropy (); it writes %s" % (writes or "nothing"))
    cap = re.search(r"\bgl_max_anisotropy\s*=\s*RG_MaxAnisotropy", null)
    if cap and wipe >= 0 and cap.start() < wipe:
        failures.append("GL_Init_NullGL sets gl_max_anisotropy before the caps memset")

    if not re.search(r"glGetFloatv_fp\s*\(\s*GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT\s*,\s*&gl_max_anisotropy\s*\)", init):
        failures.append("GL_Init's GL arm must still ask the driver for GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT")

    if not re.search(r"case\s+GL_TEXTURE_MAX_ANISOTROPY_EXT\s*:\s*t->anisotropy\s*=\s*fvalue\s*;\s*break\s*;", tp):
        failures.append("RG_TexParameter must store GL_TEXTURE_MAX_ANISOTROPY_EXT in t->anisotropy")
    if not re.search(r"t->sampler\s*=\s*NULL\s*;\s*\}\s*$", tp):
        failures.append("RG_TexParameter must drop t->sampler after a change, or "
                        "Draw_Anisotropy_f's re-apply never reaches the bound sampler")
    if not re.search(r"info\.max_anisotropy\s*=\s*t->anisotropy\s*;", smp):
        failures.append("RGT_Sampler must put t->anisotropy into info.max_anisotropy")
    if not re.search(r"memcmp\s*\(\s*&rgs_cache\[i\]\.info\s*,\s*info\s*,\s*sizeof\s*\(\s*\*info\s*\)", lookup):
        failures.append("RGT_SamplerFor must key its cache on the whole create info, "
                        "or two anisotropy levels share one sampler")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    args = ap.parse_args()
    failures = []
    run_lifted(args.root, failures)
    check_plumbing(args.root, failures)
    if failures:
        print("FAIL:\n  " + "\n  ".join(failures), file=sys.stderr)
        return 1
    print("PASS: gl_texture_anisotropy reaches the SDL_GPU sampler, capped at 16; "
          "D3D12 enables it for trilinear samplers only")
    return 0


if __name__ == "__main__":
    sys.exit(main())
