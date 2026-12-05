#!/usr/bin/env python3
"""rg_shader.c hands SDL_GPU the shader format its driver takes (#340 P7b).

tools/test_rg_sources.py pins the source text; this runs it.  The functions
that pick and load the format -- RG_EmbeddedBlob, RG_EmbeddedFormats,
RG_FormatExt, RG_PickFormat, RG_NativeBlob -- are lifted out of the real
engine/h2shared/rg_shader.c and compiled against the real rg_spirv.h, a
fake embedded table and fake SDL / console calls, then driven case by case:

  * Vulkan: SPIR-V, the SPIR-V itself handed back, entry point main;
  * D3D12: the row's DXIL and its own size (the table gives DXIL and MSL
    different sizes, so a size taken from the wrong field shows), main;
    Metal: the MSL, its size, main0;
  * RG_EmbeddedFormats: SPIR-V always, DXIL / MSL exactly when the table has
    them; a driver whose format the table lacks fails RG_PickFormat, said;
  * -gpushaders: the native blob read from <dir>/<blob>.dxil; one older than
    its .vk.spv refused; a directory without the driver's format falls back
    to the embedded table whole (rg_spv_fromdir cleared), never mixing the
    directory's SPIR-V with the table's DXIL.

Stock python3 and a C compiler (cc / gcc / clang); lint.yml.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "engine/h2shared/rg_shader.c"
HDR_DIR = ROOT / "engine/h2shared"

PRELUDE = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include "rg_spirv.h"
typedef int qboolean;
#define true 1
#define false 0
#define MAX_OSPATH 256
typedef uint32_t SDL_GPUShaderFormat;
#define SDL_GPU_SHADERFORMAT_SPIRV (1u << 1)
#define SDL_GPU_SHADERFORMAT_DXIL  (1u << 3)
#define SDL_GPU_SHADERFORMAT_MSL   (1u << 4)
#define q_snprintf snprintf
/* sys_fopen.c's non-Windows half (#647) */
#define Sys_fopen fopen
static void q_strlcpy (char *d, const char *s, size_t n) { snprintf (d, n, "%s", s); }
static int said;
static char last_said[512];
static void Con_Printf (const char *fmt, ...)
{ va_list a; va_start (a, fmt); vsnprintf (last_said, sizeof(last_said), fmt, a); va_end (a); said++; }
#define Con_SafePrintf Con_Printf
static const char *driver = "vulkan";
static const char *RG_DriverName (void) { return driver; }
static const char *SDL_GetError (void) { return "fake"; }
#define SDL_free free
/* SDL_LoadFile: the file's bytes, malloc'd, NUL past the end as SDL's. */
static void *SDL_LoadFile (const char *path, size_t *size)
{
	FILE *f = fopen (path, "rb");
	long n;
	char *p;
	if (!f)
		return NULL;
	fseek (f, 0, SEEK_END);
	n = ftell (f);
	fseek (f, 0, SEEK_SET);
	p = (char *) malloc ((size_t) n + 1);
	if (fread (p, 1, (size_t) n, f) != (size_t) n) { fclose (f); free (p); return NULL; }
	p[n] = 0;
	fclose (f);
	*size = (size_t) n;
	return p;
}
/* SDL_GetPathInfo: modify times the test sets, by path suffix. */
typedef struct { int64_t modify_time; } SDL_PathInfo;
static int64_t spv_time = 100, native_time = 200;
static int SDL_GetPathInfo (const char *path, SDL_PathInfo *info)
{
	size_t n = strlen (path);
	if (n > 7 && !strcmp (path + n - 7, ".vk.spv")) { info->modify_time = spv_time; return 1; }
	info->modify_time = native_time;
	return 1;
}

/* rg_shader.c's statics */
static char		rg_spvdir[MAX_OSPATH];
static char		rg_spvsource[MAX_OSPATH + 64];
static qboolean		rg_spv_fromdir, rg_spv_found;
static SDL_GPUShaderFormat	rg_fmt = SDL_GPU_SHADERFORMAT_SPIRV;
#define RG_PROBE_BLOB	"s2d.vert"

/* the embedded table: DXIL and MSL of different sizes, so a size read from
 * the wrong field cannot pass */
static const uint32_t spv_a[] = { 0x07230203, 1, 2, 3, 4 };
static const uint32_t spv_b[] = { 0x07230203, 5, 6, 7, 8, 9 };
static const unsigned char dxil_a[] = "DXBC-a-dxil-bytes";
static const unsigned char dxil_b[] = "DXBC-b-dxil-bytes-longer";
static const unsigned char msl_a[] = "metal a";
static const unsigned char msl_b[] = "metal b, longer";
static rg_spirv_t table_full[] = {
	{ "s2d.frag", spv_b, sizeof(spv_b), dxil_b, sizeof(dxil_b) - 1, msl_b, sizeof(msl_b) - 1 },
	{ "s2d.vert", spv_a, sizeof(spv_a), dxil_a, sizeof(dxil_a) - 1, msl_a, sizeof(msl_a) - 1 },
};
static rg_spirv_t table_spirv[] = {
	{ "s2d.frag", spv_b, sizeof(spv_b), NULL, 0, NULL, 0 },
	{ "s2d.vert", spv_a, sizeof(spv_a), NULL, 0, NULL, 0 },
};
static const rg_spirv_t *rg_spirv_tab = table_full;
static int rg_spirv_n = 2;
#define rg_spirv rg_spirv_tab
#define rg_spirv_count rg_spirv_n
'''

HARNESS = r'''
static int failures;
#define CHECK(c, what) do { if (!(c)) { printf ("FAIL %s:%d: %s\n", __func__, __LINE__, what); failures++; } } while (0)

static void reset (const char *drv, const rg_spirv_t *tab, qboolean fromdir, const char *dir)
{
	driver = drv;
	rg_spirv_tab = tab;
	rg_spv_found = true;
	rg_spv_fromdir = fromdir;
	if (dir)
		snprintf (rg_spvdir, sizeof(rg_spvdir), "%s", dir);
	snprintf (rg_spvsource, sizeof(rg_spvsource), fromdir ? "-gpushaders dir" : "the embedded table (2 blobs)");
	said = 0;
	last_said[0] = 0;
}

static void embedded (void)
{
	size_t size;
	void *owned;
	const char *entry;
	const void *p;

	rg_spirv_tab = table_full;
	CHECK (RG_EmbeddedFormats () == (SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL |
					 SDL_GPU_SHADERFORMAT_MSL), "a full table offers SPIR-V, DXIL and MSL");
	rg_spirv_tab = table_spirv;
	CHECK (RG_EmbeddedFormats () == SDL_GPU_SHADERFORMAT_SPIRV, "a SPIR-V table offers SPIR-V alone");

	reset ("vulkan", table_full, false, NULL);
	CHECK (RG_PickFormat () && rg_fmt == SDL_GPU_SHADERFORMAT_SPIRV, "Vulkan takes SPIR-V");
	p = RG_NativeBlob ("s2d.vert", spv_a, sizeof(spv_a), &size, &owned, &entry);
	CHECK (p == spv_a && size == sizeof(spv_a) && !owned && !strcmp (entry, "main"),
	       "Vulkan: the SPIR-V itself, entry main");

	reset ("direct3d12", table_full, false, NULL);
	CHECK (RG_PickFormat () && rg_fmt == SDL_GPU_SHADERFORMAT_DXIL, "D3D12 takes DXIL");
	p = RG_NativeBlob ("s2d.frag", spv_b, sizeof(spv_b), &size, &owned, &entry);
	CHECK (p == dxil_b && size == sizeof(dxil_b) - 1 && !owned && !strcmp (entry, "main"),
	       "D3D12: the row's DXIL at its DXIL size, entry main");

	reset ("metal", table_full, false, NULL);
	CHECK (RG_PickFormat () && rg_fmt == SDL_GPU_SHADERFORMAT_MSL, "Metal takes MSL");
	p = RG_NativeBlob ("s2d.frag", spv_b, sizeof(spv_b), &size, &owned, &entry);
	CHECK (p == msl_b && size == sizeof(msl_b) - 1 && !strcmp (entry, "main0"),
	       "Metal: the row's MSL at its MSL size, entry main0");
	CHECK (!RG_NativeBlob ("nope.frag", spv_b, sizeof(spv_b), &size, &owned, &entry) && said,
	       "a blob not in the table: NULL, said");

	reset ("direct3d12", table_spirv, false, NULL);
	CHECK (!RG_PickFormat () && said && strstr (last_said, "dxil"),
	       "D3D12 with a SPIR-V-only table: refused, said");
}

static void from_dir (const char *dir)
{
	size_t size;
	void *owned;
	const char *entry;
	const void *p;

	reset ("direct3d12", table_full, true, dir);
	spv_time = 100;
	native_time = 200;
	CHECK (RG_PickFormat () && rg_spv_fromdir, "a directory with s2d.vert.dxil is used for D3D12");
	p = RG_NativeBlob ("s2d.vert", spv_a, sizeof(spv_a), &size, &owned, &entry);
	CHECK (p && owned == p && size == 9 && !memcmp (p, "DIR-DXIL!", 9),
	       "the native blob is <dir>/<blob>.dxil, read and owned");
	free (owned);

	native_time = 50;
	said = 0;
	p = RG_NativeBlob ("s2d.vert", spv_a, sizeof(spv_a), &size, &owned, &entry);
	CHECK (!p && said && strstr (last_said, "older"), "a .dxil older than its .vk.spv is refused, said");
	native_time = 200;

	/* Metal: the directory has no .msl; the whole run takes the table. */
	reset ("metal", table_full, true, dir);
	CHECK (RG_PickFormat () && !rg_spv_fromdir && rg_fmt == SDL_GPU_SHADERFORMAT_MSL && said,
	       "a directory without the driver's format falls back to the embedded table whole, said");
	CHECK (strstr (rg_spvsource, "embedded") != NULL, "and says the source is the embedded table");
	p = RG_NativeBlob ("s2d.vert", spv_a, sizeof(spv_a), &size, &owned, &entry);
	CHECK (p == msl_a && !owned, "after the fallback the native blob is the table's");

	/* ...and with a SPIR-V-only table there is nothing to fall back to. */
	reset ("metal", table_spirv, true, dir);
	CHECK (!RG_PickFormat (), "no .msl in the directory and none embedded: refused");
}

int main (int argc, char **argv)
{
	(void) argc;
	embedded ();
	from_dir (argv[1]);
	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''

NAMES = (
    (r"^static const rg_spirv_t \*RG_EmbeddedBlob \(const char \*blob\)\s*$", "RG_EmbeddedBlob"),
    (r"^SDL_GPUShaderFormat RG_EmbeddedFormats \(void\)\s*$", "RG_EmbeddedFormats"),
    (r"^static const char \*RG_FormatExt \(SDL_GPUShaderFormat f\)\s*$", "RG_FormatExt"),
    (r"^static qboolean RG_PickFormat \(void\)\s*$", "RG_PickFormat"),
    (r"^static const void \*RG_NativeBlob \(", "RG_NativeBlob"),
)


def function(text, head_rx, what):
    m = re.search(head_rx, text, flags=re.M)
    if not m:
        raise AssertionError("cannot find " + what + " in rg_shader.c")
    brace = text.index("{", m.start())
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[m.start():end]


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    src = SRC.read_text()
    try:
        lifted = "\n\n".join(function(src, rx, what) for rx, what in NAMES)
    except AssertionError as e:
        sys.exit("FAIL: %s" % e)
    with tempfile.TemporaryDirectory() as td:
        t = Path(td)
        d = t / "gpushaders"
        d.mkdir()
        (d / "s2d.vert.vk.spv").write_bytes(b"\x03\x02\x23\x07" + b"\0" * 16)
        (d / "s2d.vert.dxil").write_bytes(b"DIR-DXIL!")
        c = t / "harness.c"
        c.write_text(PRELUDE + "\n" + lifted + "\n" + HARNESS)
        exe = t / "harness"
        r = subprocess.run([cc, "-std=gnu99", "-Wall", "-Werror=implicit-function-declaration",
                            "-Wno-unused-function", "-DUSE_SDL_GPU", "-I", str(HDR_DIR),
                            "-o", str(exe), str(c)], capture_output=True, text=True)
        if r.returncode:
            sys.exit("FAIL: the lifted rg_shader.c functions do not build:\n" + r.stderr[-3000:])
        r = subprocess.run([str(exe), str(d)], capture_output=True, text=True)
        if r.returncode:
            sys.exit("FAIL: rg_shader.c picks or loads the wrong format:\n" + (r.stdout + r.stderr)[-3000:])
    print("PASS rg_shader.c hands SDL_GPU the driver's format: SPIR-V for Vulkan, the row's DXIL / MSL "
          "at its own size for D3D12 / Metal (main0), a missing format refused, and -gpushaders "
          "native blobs read, refused when stale, or replaced by the table whole (#340 P7b)")


if __name__ == "__main__":
    main()
