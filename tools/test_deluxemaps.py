#!/usr/bin/env python3
"""Deluxemaps: a map's baked light direction for the normal and gloss maps
(#1304 L3).

Three parts, each against the code as written:

  loader    gl_model.c's Mod_LoadDeluxemap, lifted out with the Rust readers
            and compiled under AddressSanitizer, every file it is offered in
            a heap block of exactly its size: maps/NAME.lux, luxs/NAME.lux,
            maps/NAME.dlit and the BSPX LIGHTINGDIR lump are tried in that
            order and the first usable one wins (FTEQW's order); a file is
            usable only as QLIT version 1 at exactly 8 + 3 bytes a lighting
            sample, the lump only at exactly 3 bytes a sample -- a stale
            sidecar (karma2's testswishad.lux is one) is reported and passed
            over; a file shorter than its header is never read past; a file
            from a gamedir below the map's is ignored, as a .lit is; a map
            with no lighting takes none; a rejected file goes back to the
            hunk.  Against a Python oracle, with 300 seeded random cases.

  atlas     gl_rsurf.c's LM_BuildDeluxemapBlock and LM_FillGutter, lifted out,
            each face's samples and directions in heap blocks of exactly
            their size: one direction per luxel, every style's weighted by
            its brightness and normalised (FTEQW's Surf_BuildDeluxMap), byte
            128 as zero (ericw's (x + 1) * 128), ericw's -t axis turned into
            the shader's +v, a luxel no light reaches pointing out of the
            face, stored as (d + 1) / 2 with alpha 255; a face with no
            direction is alpha 0; styles end at the first 255; the gutter
            copies the edge.  Against a Python oracle, with 300 random faces.

  pins      the shader side and the wiring: material.inc's world direction is
            the fixed MAT_LIGHTDIR, exactly as before, unless the frame has
            a deluxemap and the face has a direction (so a map without one
            draws as it did); the opaque world stage and every non-OIT world
            stage read it, the OIT twins (16 of 16 SDL_GPU samplers already)
            do not; u_deluxe is WorldFrag's lmstyles.z, set while r_deluxemapping
            is on and either the atlas or per-page deluxemaps are live, with
            the active direction texture bound at DELUXEMAP_TMU (per-page binds
            switching at all three per-page lightmap bind sites), a unit of its
            own below RT_MAX_TEXTURE_UNITS; deluxemaps are built after the
            atlas/per-page decision in GL_BuildLightmaps and dropped on
            R_FreeWorldVBO; the loader runs right after the lighting.

Then every mutant in MUTANTS must fail one of them.

    python3 tools/test_deluxemaps.py [--quick]
"""
from pathlib import Path
import math
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from test_bspx import base_bsp, block, build_readers, BSPX, BSPXH, TEXTURE, Fail, ASAN_ENV  # noqa: E402

GLMOD = "engine/h2shared/gl_model.c"
GLMODH = "engine/h2shared/gl_model.h"
RSURF = "engine/hexen2/gl_rsurf.c"
MATERIAL = "engine/shaders/material.inc"
WORLDINC = "engine/shaders/world.inc"
SWORLD = "engine/shaders/sworld_frag.glsl"
SOPAQUE = "engine/shaders/sworld_opaque_frag.glsl"
UNIFC = "engine/h2shared/gl_uniforms.c"
SHADERC = "engine/h2shared/gl_shader.c"
SHADERH = "engine/h2shared/gl_shader.h"
TEXBINDH = "engine/h2shared/gl_texbind.h"
RMAIN = "engine/hexen2/gl_rmain.c"
RMISC = "engine/hexen2/gl_rmisc.c"
USAGE = "USAGE.md"
EXTENDED = ".github/workflows/extended.yml"
FILES = (BSPX, BSPXH, TEXTURE, GLMOD, GLMODH, RSURF, MATERIAL, WORLDINC, SWORLD, SOPAQUE, UNIFC, SHADERC,
         SHADERH, TEXBINDH, RMAIN, RMISC, USAGE, EXTENDED)

SAN = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]


def read(rel):
    return (ROOT / rel).read_text()


def expect(cond, what):
    if not cond:
        raise Fail(what)


def build(cc, td, name, src, extra=()):
    path = Path(td) / (name + ".c")
    path.write_text(src)
    exe = Path(td) / name
    r = subprocess.run([cc, "-std=gnu11", "-O1", "-w", *SAN, "-I", td, "-o", str(exe), str(path), *extra, "-lm"],
                       capture_output=True, text=True)
    if r.returncode:
        raise Fail("does not build: %s:\n%s" % (name, r.stderr[-2000:]))
    return exe


def execute(exe, arg, what):
    r = subprocess.run([str(exe), str(arg)], capture_output=True, text=True, env=ASAN_ENV)
    if r.returncode:
        raise Fail("%s (exit %d):\n%s%s" % (what, r.returncode, r.stdout[-1500:], r.stderr[-2000:]))
    return r.stdout


# ---------------------------------------------------------------------------
# loader: Mod_LoadDeluxemap

LOADER_SHIM = r"""
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bspx.h"
#include "cl_texture.h"
typedef unsigned char byte;
#define MAX_QPATH 64
typedef struct { char name[MAX_QPATH]; byte *lightdata; byte *deluxdata; unsigned int path_id; } qmodel_t;
static qmodel_t	model, *loadmodel = &model;
static bspx_t	mod_bspx;
static long	mod_lightsamples;
long		fs_filesize;
static char	printed[8192];
static void Con_Printf (const char *fmt, ...)
{
	va_list	a;
	va_start (a, fmt);
	vsnprintf (printed + strlen (printed), sizeof(printed) - strlen (printed), fmt, a);
	va_end (a);
}
#define Con_DPrintf(...) ((void)0)
#define Con_Diagf(...) ((void)0)
#define q_snprintf snprintf
static void q_strlcpy (char *d, const char *s, size_t n) { snprintf (d, n, "%s", s); }
/* common.c's, as it reads */
static void COM_StripExtension (const char *in, char *out, size_t outsize)
{
	int	length;
	if (!*in) { *out = '\0'; return; }
	if (in != out)
		q_strlcpy (out, in, outsize);
	length = (int)strlen(out) - 1;
	while (length > 0 && out[length] != '.')
	{
		--length;
		if (out[length] == '/')
			return;
	}
	if (length > 0)
		out[length] = '\0';
}
static const char *COM_SkipPath (const char *p)
{
	const char *last = p;
	for (; *p; p++)
		if (*p == '/')
			last = p + 1;
	return last;
}

/* the hunk: a stack of exact-size heap blocks */
static void	*hunk[64];
static int	hunk_n;
static int Hunk_LowMark (void) { return hunk_n; }
static void Hunk_FreeToLowMark (int mark) { while (hunk_n > mark) free (hunk[--hunk_n]); }
static void *Hunk_AllocName (long size, const char *name)
{
	(void) name;
	return hunk[hunk_n++] = calloc (1, size ? size : 1);
}

/* the files the case offers, and the names asked for */
typedef struct { char name[64]; unsigned int path_id; long len; byte *data; } file_t;
static file_t	files[8];
static int	numfiles;
static char	asked[512];
static byte *FS_LoadHunkFile (const char *name, unsigned int *path_id)
{
	int	i;
	snprintf (asked + strlen (asked), sizeof(asked) - strlen (asked), "%s,", name);
	for (i = 0; i < numfiles; i++)
	{
		if (strcmp (files[i].name, name))
			continue;
		hunk[hunk_n] = malloc (files[i].len ? files[i].len : 1);
		memcpy (hunk[hunk_n], files[i].data, files[i].len);
		fs_filesize = files[i].len;
		*path_id = files[i].path_id;
		return hunk[hunk_n++];
	}
	fs_filesize = -1;
	return NULL;
}
"""

LOADER_DRIVER = r"""
static unsigned rd (FILE *f)
{
	unsigned char	b[4];
	if (fread (b, 1, 4, f) != 4)
		exit (3);
	return b[0] | (b[1] << 8) | (b[2] << 16) | ((unsigned) b[3] << 24);
}

static byte *rdbytes (FILE *f, long n)
{
	byte	*p = malloc (n ? n : 1);
	if (n && fread (p, 1, n, f) != (size_t) n)
		exit (3);
	return p;
}

int main (int argc, char **argv)
{
	FILE	*f = fopen (argv[1], "rb");
	unsigned	n = rd (f), c;
	(void) argc;
	for (c = 0; c < n; c++)
	{
		long		bsplen, i;
		byte		*bsp, *light;
		int		lumps[30];
		byte		*name;

		mod_lightsamples = (long) rd (f);
		light = rd (f) ? calloc (1, mod_lightsamples * 3 + 1) : NULL;
		model.path_id = rd (f);
		name = rdbytes (f, 64);
		memcpy (model.name, name, 64);
		free (name);
		numfiles = (int) rd (f);
		for (i = 0; i < numfiles; i++)
		{
			name = rdbytes (f, 64);
			memcpy (files[i].name, name, 64);
			free (name);
			files[i].path_id = rd (f);
			files[i].len = (long) rd (f);
			files[i].data = rdbytes (f, files[i].len);
		}
		bsplen = (long) rd (f);
		bsp = rdbytes (f, bsplen);
		memcpy (lumps, bsp + 4, sizeof(lumps));
		if (BSPX_Setup (&mod_bspx, bsp, bsplen, lumps, 15) == BSPX_BAD)
			return 4;
		model.lightdata = light;
		model.deluxdata = (byte *) 0x1;		/* must be set either way */
		printed[0] = asked[0] = 0;
		hunk_n = 0;

		Mod_LoadDeluxemap ();

		printf ("asked %s\n", asked);
		if (!model.deluxdata)
			printf ("result none\n");
		else if (model.deluxdata == (byte *) 0x1)
			printf ("result untouched\n");
		else
		{
			printf ("result ");
			for (i = 0; i < mod_lightsamples * 3; i++)
				printf ("%02x", model.deluxdata[i]);
			printf ("\n");
		}
		printf ("live %d\n", hunk_n);
		for (i = 0; printed[i]; i++)
			if (printed[i] == '\n')
				printed[i] = '|';
		printf ("printed %s\n", printed);
		Hunk_FreeToLowMark (0);
		for (i = 0; i < numfiles; i++)
			free (files[i].data);
		free (bsp);
		free (light);
	}
	return 0;
}
"""

NAMES = ("{0}.lux", "luxs/{0}.lux", "{0}.dlit")


def qlit(payload, version=1, magic=b"QLIT"):
    return magic + struct.pack("<i", version) + payload


def loader_oracle(case):
    """(names asked, chosen payload or None, live hunk blocks, things printed)"""
    samples, haslight, model_pid, name, files, lump = case
    stem = name[:-4] if name.endswith(".bsp") else name
    short = stem.rsplit("/", 1)[-1]
    if not haslight or samples <= 0:
        return [], None, 0, []
    want = samples * 3
    asked, printed = [], []
    for i, fmt in enumerate(NAMES):
        fname = fmt.format(short if i == 1 else stem)
        asked.append(fname)
        hit = [f for f in files if f[0] == fname]
        if not hit:
            continue
        _, pid, data = hit[0]
        if pid < model_pid:
            continue
        if len(data) < 8 or data[:4] != b"QLIT":
            printed.append("is not a deluxemap")
        elif struct.unpack_from("<i", data, 4)[0] != 1:
            printed.append("deluxemap version")
        elif len(data) - 8 != want:
            printed.append("Outdated deluxemap")
        else:
            return asked, data[8:], 1, printed
    if lump is None or len(lump) == 0:
        return asked, None, 0, printed
    if len(lump) != want:
        printed.append("LIGHTINGDIR is")
        return asked, None, 0, printed
    return asked, lump, 1, printed


def loader_case_bytes(case):
    samples, haslight, model_pid, name, files, lump = case
    out = struct.pack("<III", samples, haslight, model_pid) + name.encode().ljust(64, b"\0")
    out += struct.pack("<I", len(files))
    for fname, pid, data in files:
        out += fname.encode().ljust(64, b"\0") + struct.pack("<II", pid, len(data)) + data
    b = base_bsp()
    b.bspx = [] if lump is None else [("LIGHTINGDIR", lump)]
    bsp = b.write()
    return out + struct.pack("<I", len(bsp)) + bsp


def payload(samples, tag):
    return bytes((tag * 37 + i * 11) & 255 for i in range(samples * 3))


def loader_cases():
    S = 5
    lux, luxs, dlit = "maps/e1m1.lux", "luxs/e1m1.lux", "maps/e1m1.dlit"
    good = {n: qlit(payload(S, k + 1)) for k, n in enumerate((lux, luxs, dlit))}
    lump = payload(S, 9)
    cases = [
        ("nothing", (S, 1, 1, "maps/e1m1.bsp", [], None)),
        (".lux", (S, 1, 1, "maps/e1m1.bsp", [(lux, 1, good[lux])], None)),
        ("all four: .lux wins", (S, 1, 1, "maps/e1m1.bsp", [(n, 1, good[n]) for n in good], lump)),
        ("luxs/ over .dlit and the lump", (S, 1, 1, "maps/e1m1.bsp", [(luxs, 1, good[luxs]), (dlit, 1, good[dlit])], lump)),
        (".dlit over the lump", (S, 1, 1, "maps/e1m1.bsp", [(dlit, 1, good[dlit])], lump)),
        ("the lump alone", (S, 1, 1, "maps/e1m1.bsp", [], lump)),
        ("stale .lux, then luxs/", (S, 1, 1, "maps/e1m1.bsp", [(lux, 1, qlit(payload(S + 1, 1))), (luxs, 1, good[luxs])], None)),
        ("stale .lux (short), then the lump", (S, 1, 1, "maps/e1m1.bsp", [(lux, 1, qlit(payload(S, 1)[:-3]))], lump)),
        ("stale .lux alone", (S, 1, 1, "maps/e1m1.bsp", [(lux, 1, qlit(payload(S + 2, 1)))], None)),
        ("not QLIT", (S, 1, 1, "maps/e1m1.bsp", [(lux, 1, qlit(payload(S, 1), magic=b"QLUX"))], lump)),
        ("version 2", (S, 1, 1, "maps/e1m1.bsp", [(lux, 1, qlit(payload(S, 1), version=2))], lump)),
        ("4-byte file", (S, 1, 1, "maps/e1m1.bsp", [(lux, 1, b"QLIT")], None)),
        ("7-byte file", (S, 1, 1, "maps/e1m1.bsp", [(lux, 1, b"QLIT\x01\x00\x00")], None)),
        ("empty file", (S, 1, 1, "maps/e1m1.bsp", [(lux, 1, b"")], lump)),
        ("header only, no samples", (S, 1, 1, "maps/e1m1.bsp", [(lux, 1, qlit(b""))], None)),
        ("lower gamedir .lux", (S, 1, 2, "maps/e1m1.bsp", [(lux, 1, good[lux])], lump)),
        ("higher gamedir .lux", (S, 1, 2, "maps/e1m1.bsp", [(lux, 3, good[lux])], lump)),
        ("lump too long", (S, 1, 1, "maps/e1m1.bsp", [], payload(S + 1, 9))),
        ("lump too short", (S, 1, 1, "maps/e1m1.bsp", [], payload(S, 9)[:-1])),
        ("lump empty", (S, 1, 1, "maps/e1m1.bsp", [], b"")),
        ("no lighting", (S, 0, 1, "maps/e1m1.bsp", [(lux, 1, good[lux])], lump)),
        ("no samples", (0, 1, 1, "maps/e1m1.bsp", [(lux, 1, qlit(b""))], b"")),
        ("a brush model's own .bsp", (2, 1, 1, "maps/b_door.bsp", [("luxs/b_door.lux", 1, qlit(payload(2, 4)))], None)),
        ("a name with no extension", (2, 1, 1, "maps/x", [("maps/x.lux", 1, qlit(payload(2, 4)))], None)),
    ]
    rng = random.Random(1304)
    for k in range(300):
        s = rng.randint(1, 9)
        model_pid = rng.randint(0, 3)
        fl = []
        for n in (lux, luxs, dlit):
            r = rng.random()
            if r < 0.4:
                continue
            ln = s if r < 0.75 else rng.choice([s - 1, s + 1, 0])
            data = qlit(payload(max(ln, 0), rng.randint(0, 99)),
                        version=1 if rng.random() < 0.85 else rng.choice([0, 2, -1]),
                        magic=b"QLIT" if rng.random() < 0.9 else b"QLIX")
            if rng.random() < 0.08:
                data = data[:rng.randint(0, 7)]
            fl.append((n, rng.randint(0, 3), data))
        lp = rng.random()
        lmp = None if lp < 0.3 else payload(s if lp < 0.7 else s + rng.choice([-1, 1]), rng.randint(0, 99))
        if lmp is not None and rng.random() < 0.05:
            lmp = b""
        cases.append(("random %d" % k, (s, 1 if rng.random() < 0.95 else 0, model_pid, "maps/e1m1.bsp", fl, lmp)))
    return cases


def check_loader(cc, td, texts):
    g = texts[GLMOD]
    src = LOADER_SHIM + block(g, "static void Mod_LoadDeluxemap (", GLMOD) + LOADER_DRIVER
    (Path(td) / "bspx.h").write_text(texts[BSPXH])
    exe = build(cc, td, "deluxe_loader", src, build_readers(td, texts))
    cases = loader_cases()
    inp = Path(td) / "loader.bin"
    inp.write_bytes(struct.pack("<I", len(cases)) + b"".join(loader_case_bytes(c) for _, c in cases))
    lines = execute(exe, inp, "Mod_LoadDeluxemap under ASan").splitlines()
    expect(len(lines) == 4 * len(cases), "Mod_LoadDeluxemap: driver printed %d lines for %d cases" % (len(lines), len(cases)))
    for k, (label, case) in enumerate(cases):
        asked, result, live, printed = lines[4 * k:4 * k + 4]
        want_asked, want, want_live, want_printed = loader_oracle(case)
        got_asked = [a for a in asked[len("asked "):].split(",") if a]
        expect(got_asked == want_asked, "Mod_LoadDeluxemap, %s: asked for %s, want %s" % (label, got_asked, want_asked))
        got = result[len("result "):]
        expect(got != "untouched", "Mod_LoadDeluxemap, %s: left deluxdata as it found it" % label)
        expect(got == ("none" if want is None else want.hex()),
               "Mod_LoadDeluxemap, %s: took %s, want %s" % (label, got, "none" if want is None else want.hex()))
        expect(live == "live %d" % want_live,
               "Mod_LoadDeluxemap, %s: %s blocks left on the hunk, want %d (a rejected file must go back)"
               % (label, live, want_live))
        for p in want_printed:
            expect(p in printed, "Mod_LoadDeluxemap, %s: did not report %r (%s)" % (label, p, printed))


# ---------------------------------------------------------------------------
# atlas: LM_BuildDeluxemapBlock

ATLAS_SHIM = r"""
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char byte;
typedef int qboolean;
#define MAXLIGHTMAPS 4
#define LM_GUTTER 2
static int lightmap_bytes = 4;
@MSURFLM@
typedef struct { int extents[2]; byte styles[MAXLIGHTMAPS]; byte *samples; const msurflm_t *lm; } msurface_t;
@MACROS@
"""

ATLAS_DRIVER = r"""
static unsigned rd (FILE *f)
{
	unsigned char	b[4];
	if (fread (b, 1, 4, f) != 4)
		exit (3);
	return b[0] | (b[1] << 8) | (b[2] << 16) | ((unsigned) b[3] << 24);
}

/* per case: width, height, the four styles, how many maps of data, whether
 * it has a direction, then the samples and the directions, maps * w * h * 3
 * bytes each.  Prints the whole padded block. */
int main (int argc, char **argv)
{
	FILE	*f = fopen (argv[1], "rb");
	unsigned	n = rd (f), c;
	(void) argc;
	for (c = 0; c < n; c++)
	{
		msurface_t	s;
		msurflm_t	lm;
		int		w = (int) rd (f), h = (int) rd (f), k, maps, hasdir;
		long		size, pw, ph, i;
		byte		*samples, *dir, *blk;

		memset (&s, 0, sizeof(s));
		memset (&lm, 0, sizeof(lm));
		for (k = 0; k < 4; k++)
			s.styles[k] = (byte) rd (f);
		maps = (int) rd (f);
		hasdir = (int) rd (f);
		lm.size[0] = w;
		lm.size[1] = h;
		s.lm = &lm;
		size = (long) maps * w * h * 3;
		samples = malloc (size ? size : 1);
		dir = malloc (size ? size : 1);
		if (size && (fread (samples, 1, size, f) != (size_t) size || fread (dir, 1, size, f) != (size_t) size))
			return 3;
		s.samples = maps ? samples : NULL;
		pw = w + LM_GUTTER * 2;
		ph = h + LM_GUTTER * 2;
		blk = malloc (pw * ph * 4);
		memset (blk, 0xa5, pw * ph * 4);
		LM_BuildDeluxemapBlock (&s, hasdir ? dir : NULL, blk + (LM_GUTTER * pw + LM_GUTTER) * 4, (int) pw * 4);
		for (i = 0; i < pw * ph * 4; i++)
			printf ("%02x", blk[i]);
		printf ("\n");
		free (samples);
		free (dir);
		free (blk);
	}
	return 0;
}
"""


def f32(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def atlas_oracle(w, h, styles, samples, dirs, hasdir):
    """The padded block, as bytes."""
    gut = 2
    pw, ph = w + 2 * gut, h + 2 * gut
    core = []
    nmaps = 0
    while nmaps < 4 and styles[nmaps] != 255:
        nmaps += 1
    for t in range(h):
        row = []
        for s in range(w):
            if not hasdir or samples is None:
                row.append((128, 128, 255, 0))
                continue
            n = t * w + s
            acc = [0, 0, 0]
            for m in range(nmaps):
                o = (m * w * h + n) * 3
                wgt = samples[o] + samples[o + 1] + samples[o + 2]
                for k in range(3):
                    acc[k] += wgt * (dirs[o + k] - 128)
            # float32, step for step as the C does it (each double result
            # rounded to float is the float result: 53 >= 2 * 24 + 2)
            v = [f32(acc[0]), f32(-acc[1]), f32(acc[2])]
            ln = f32(f32(f32(v[0] * v[0]) + f32(v[1] * v[1])) + f32(v[2] * v[2]))
            if ln > 0:
                inv = f32(1.0 / f32(math.sqrt(ln)))
                v = [f32(x * inv) for x in v]
            else:
                v = [0.0, 0.0, 1.0]
            row.append(tuple(min(255, max(0, int(math.floor(f32(f32(f32(x + 1.0) * 127.5) + 0.5))))) for x in v)
                       + (255,))
        core.append(row)
    out = []
    for t in range(ph):
        ct = min(max(t - gut, 0), h - 1)
        for s in range(pw):
            cs = min(max(s - gut, 0), w - 1)
            out.append(core[ct][cs])
    return out


def atlas_cases():
    def face(w, h, styles, maps, hasdir, samp, dirs):
        return (w, h, styles, maps, hasdir, bytes(samp), bytes(dirs))
    one = (0, 255, 255, 255)
    cases = [
        ("straight out", face(1, 1, one, 1, 1, [10, 20, 30], [128, 128, 255])),
        ("ericw's +y is the shader's -v", face(1, 1, one, 1, 1, [50, 50, 50], [128, 255, 128])),
        ("ericw's -y is the shader's +v", face(1, 1, one, 1, 1, [50, 50, 50], [128, 0, 128])),
        ("+x stays +x", face(1, 1, one, 1, 1, [50, 50, 50], [255, 128, 128])),
        ("no light: out of the face", face(1, 1, one, 1, 1, [0, 0, 0], [255, 0, 128])),
        ("zero direction: out of the face", face(1, 1, one, 1, 1, [9, 9, 9], [128, 128, 128])),
        ("no direction", face(2, 3, one, 1, 0, [7] * 18, [200] * 18)),
        ("no samples", face(2, 2, one, 0, 1, [], [])),
        ("the bright style decides", face(1, 1, (0, 1, 255, 255), 2, 1,
                                           [200, 200, 200, 10, 10, 10], [255, 128, 128, 128, 255, 128])),
        ("styles end at 255", face(1, 1, (0, 255, 3, 255), 3, 1,
                                   [10, 10, 10, 0, 0, 0, 250, 250, 250], [128, 128, 255, 0, 0, 0, 255, 128, 128])),
        ("four styles", face(2, 1, (0, 1, 2, 3), 4, 1, list(range(24)), [(37 * i) & 255 for i in range(24)])),
        ("gutter copies the edge", face(3, 2, one, 1, 1, [9, 8, 7] * 6,
                                        [128, 128, 255, 255, 128, 128, 0, 128, 128, 128, 255, 128, 128, 0, 128, 200, 60, 90])),
    ]
    rng = random.Random(4013)
    for k in range(300):
        w, h = rng.randint(1, 7), rng.randint(1, 6)
        nm = rng.randint(0, 4)
        styles = [rng.randint(0, 63) for _ in range(nm)] + [255] * (4 - nm)
        if nm and rng.random() < 0.2:
            styles[rng.randrange(4)] = 255
        size = nm * w * h * 3
        samp = [rng.choice([0, 0, rng.randint(0, 255)]) if rng.random() < 0.1 else rng.randint(0, 255)
                for _ in range(size)]
        dirs = [rng.randint(0, 255) for _ in range(size)]
        cases.append(("random %d" % k, face(w, h, tuple(styles), nm, 1 if rng.random() < 0.9 else 0, samp, dirs)))
    return cases


def check_atlas(cc, td, texts):
    r, h = texts[RSURF], texts[GLMODH]
    lm = h[h.index("typedef struct msurflm_s"):h.index("typedef struct msurface_s")]
    macros = "\n".join(line for line in h.splitlines() if line.startswith("#define SURF_LM"))
    expect(macros.count("#define") == 2, "gl_model.h: SURF_LMWIDTH / SURF_LMHEIGHT not found")
    src = (ATLAS_SHIM.replace("@MSURFLM@", lm).replace("@MACROS@", macros)
           + block(r, "static void LM_FillGutterBpp (", RSURF) + "\n"
           + block(r, "static void LM_BuildDeluxemapBlock (", RSURF) + ATLAS_DRIVER)
    exe = build(cc, td, "deluxe_atlas", src)
    cases = atlas_cases()
    data = bytearray(struct.pack("<I", len(cases)))
    for _, (w, hh, styles, maps, hasdir, samp, dirs) in cases:
        data += struct.pack("<II4III", w, hh, *styles, maps, hasdir) + samp + dirs
    inp = Path(td) / "atlas.bin"
    inp.write_bytes(bytes(data))
    lines = execute(exe, inp, "LM_BuildDeluxemapBlock under ASan").splitlines()
    expect(len(lines) == len(cases), "LM_BuildDeluxemapBlock: %d blocks for %d cases" % (len(lines), len(cases)))
    for (label, (w, hh, styles, maps, hasdir, samp, dirs)), line in zip(cases, lines):
        got = bytes.fromhex(line)
        want = atlas_oracle(w, hh, styles, samp if maps else None, dirs, hasdir)
        for i, px in enumerate(want):
            g = got[4 * i:4 * i + 4]
            expect(tuple(g) == px, "LM_BuildDeluxemapBlock, %s: texel %d of the %dx%d padded block is %s, want %s"
                   % (label, i, w + 4, hh + 4, tuple(g), px))
    # the exact points: no rounding slack where none is needed
    exact = {"straight out": (128, 128, 255, 255), "ericw's +y is the shader's -v": (128, 0, 128, 255),
             "ericw's -y is the shader's +v": (128, 255, 128, 255), "+x stays +x": (255, 128, 128, 255),
             "no light: out of the face": (128, 128, 255, 255), "no direction": (128, 128, 255, 0)}
    for (label, _), line in zip(cases, lines):
        if label in exact:
            got = tuple(bytes.fromhex(line)[(2 * 5 + 2) * 4:(2 * 5 + 2) * 4 + 4]) if label != "no direction" \
                else tuple(bytes.fromhex(line)[(2 * 6 + 2) * 4:(2 * 6 + 2) * 4 + 4])
            expect(got == exact[label], "LM_BuildDeluxemapBlock, %s: %s, want exactly %s" % (label, got, exact[label]))


# ---------------------------------------------------------------------------
# pages: LM_BuildDeluxemap, LM_DeleteDeluxemap, LM_BindSurfaceMaps,
#        R_LightStyles_FrameSetup (both atlas and per-page gl_lmatlas 0 paths)

PAGES_SHIM = r"""
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char byte;
typedef int qboolean;
typedef unsigned int GLuint;
typedef unsigned int GLenum;
#define true 1
#define false 0
#define MAXLIGHTMAPS 4
#define MAX_LIGHTMAPS 8
#define MAX_MODELS 8
#define LM_GUTTER 2
#define BLOCK_WIDTH 16
#define BLOCK_HEIGHT 16
#define LM_ATLAS_COLS 2
#define LM_ATLAS_WIDTH (LM_ATLAS_COLS * BLOCK_WIDTH)
#define SURF_DRAWTILED 0x20
#define DELUXEMAP_TMU 20
#define LMSTYLE_TMU 10
#define GL_TEXTURE_2D 0x0DE1
#define GL_LINEAR 0x2601
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_RGBA 0x1908
#define GL_RGBA8 0x8058
#define GL_RGBA16F 0x881A
#define GL_UNSIGNED_BYTE 0x1401
#define GL_NO_ERROR 0
#define GL_OUT_OF_MEMORY 0x0505
#define mod_brush 0
#define mod_alias 1
@MSURFLM@
typedef struct {
	int flags;
	int extents[2];
	int light_s, light_t;
	int lightmaptexturenum;
	byte styles[MAXLIGHTMAPS];
	byte *samples;
	const msurflm_t *lm;
} msurface_t;
@MACROS@
typedef struct {
	char name[64];
	int type;
	int numsurfaces;
	msurface_t *surfaces;
	byte *lightdata;
	byte *deluxdata;
} qmodel_t;
static struct { qmodel_t *worldmodel; qmodel_t *model_precache[MAX_MODELS]; } cl;
static struct { int integer; } r_deluxemapping = {1}, gl_overbright = {1};
static GLuint lightmap_textures[MAX_LIGHTMAPS] = {101, 102, 103, 104, 105, 106, 107, 108};
static GLuint lm_atlas_texture;
static int lm_atlas_height;
static int lm_pages_used;
static qboolean lm_gpu_styles;
static GLuint lm_style_layers[3];
static GLuint lm_deluxe_texture;
static GLuint lm_deluxe_pages_tex[MAX_LIGHTMAPS];
static int lm_deluxe_pages;
/* Simulate HDR lightmaps active so any accidental HDR internalformat leaks immediately */
static GLenum lightmap_internalformat = GL_RGBA16F;
static int lightmap_bytes = 8;

/* Mock GL state */
#define MAX_MOCK_TEX 64
typedef struct {
	int live;
	GLenum internalfmt;
	GLenum filter_min, filter_mag, wrap;
	int w, h;
	byte *pixels;
} mock_tex_t;
static mock_tex_t mock_tex[MAX_MOCK_TEX];
static GLuint next_tex_id = 1;
static GLuint slot_bound[32];
static int slot_binds[32];
static int reset_bindings_calls;
static GLenum inject_gl_error = GL_NO_ERROR;
static GLenum fail_next_upload = GL_NO_ERROR;
static float last_lmstyles[3];

static GLenum LM_GetError (void)
{
	GLenum e = inject_gl_error;
	inject_gl_error = GL_NO_ERROR;
	return e;
}
static void R_GenTextures (int n, GLuint *out)
{
	int i;
	for (i = 0; i < n; i++)
	{
		GLuint id = next_tex_id++;
		if (id >= MAX_MOCK_TEX) abort ();
		memset (&mock_tex[id], 0, sizeof(mock_tex[id]));
		mock_tex[id].live = 1;
		out[i] = id;
	}
}
static void R_DeleteTextures (int n, const GLuint *ids)
{
	int i;
	for (i = 0; i < n; i++)
	{
		GLuint id = ids[i];
		if (!id || id >= MAX_MOCK_TEX || !mock_tex[id].live)
			abort ();
		free (mock_tex[id].pixels);
		memset (&mock_tex[id], 0, sizeof(mock_tex[id]));
	}
}
static void R_BindTextureSlot (int slot, GLuint tex)
{
	if (slot < 0 || slot >= 32) abort ();
	slot_bound[slot] = tex;
	slot_binds[slot]++;
}
static void R_ResetTextureBindings (void) { reset_bindings_calls++; }
static void R_TexSetFilter (GLenum tgt, GLuint tex, GLenum minf, GLenum magf)
{
	(void)tgt;
	if (!tex || tex >= MAX_MOCK_TEX || !mock_tex[tex].live) abort ();
	mock_tex[tex].filter_min = minf;
	mock_tex[tex].filter_mag = magf;
}
static void R_TexSetWrap (GLenum tgt, GLuint tex, GLenum wrap)
{
	(void)tgt;
	if (!tex || tex >= MAX_MOCK_TEX || !mock_tex[tex].live) abort ();
	mock_tex[tex].wrap = wrap;
}
static void R_TexImage2D (GLenum tgt, GLuint tex, int level, GLenum internalfmt,
			  int w, int h, GLenum fmt, GLenum type, const void *data)
{
	(void)tgt; (void)level; (void)fmt; (void)type;
	if (!tex || tex >= MAX_MOCK_TEX || !mock_tex[tex].live) abort ();
	free (mock_tex[tex].pixels);
	mock_tex[tex].internalfmt = internalfmt;
	mock_tex[tex].w = w;
	mock_tex[tex].h = h;
	mock_tex[tex].pixels = (byte *) malloc ((size_t)w * h * 4);
	memcpy (mock_tex[tex].pixels, data, (size_t)w * h * 4);
	if (fail_next_upload != GL_NO_ERROR)
	{
		inject_gl_error = fail_next_upload;
		fail_next_upload = GL_NO_ERROR;
	}
}
static qboolean LM_GpuStylesWanted (void) { return false; }
static qboolean GL_LM_IsHDR (void) { return false; }
static void R_RebuildAllLightmaps (void) {}
static void R_SetWorldLMStyles (float on, float shift, float deluxe)
{
	last_lmstyles[0] = on;
	last_lmstyles[1] = shift;
	last_lmstyles[2] = deluxe;
}
#define Con_Printf(...) ((void)0)
#define Con_Diagf(...) ((void)0)
#define Con_Tracef(...) ((void)0)
#define Con_Count(x) ""
"""

PAGES_DRIVER = r"""
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fprintf (stderr, "PAGES FAIL %d: ", __LINE__); fprintf (stderr, __VA_ARGS__); fprintf (stderr, "\n"); fails++; } } while (0)

static int count_live_tex (void)
{
	int i, n = 0;
	for (i = 1; i < MAX_MOCK_TEX; i++)
		if (mock_tex[i].live) n++;
	return n;
}

static void check_px (const mock_tex_t *t, int x, int y, byte r, byte g, byte b, byte a, const char *what)
{
	const byte *p = t->pixels + ((size_t)y * t->w + x) * 4;
	CHECK (p[0] == r && p[1] == g && p[2] == b && p[3] == a,
	       "%s at (%d,%d): got (%u,%u,%u,%u) want (%u,%u,%u,%u)",
	       what, x, y, p[0], p[1], p[2], p[3], r, g, b, a);
}

int main (void)
{
	/* Three surfaces on pages 0, 1, 2 with distinct light directions, plus a tiled
	 * surface and a no-samples surface, plus a second brush model with no deluxdata. */
	static byte lightdata[12 * 3];
	static byte deluxdata[12 * 3];
	msurface_t surfs[5], nodlx_surf;
	qmodel_t world, bmod;
	int i;

	for (i = 0; i < 12; i++)
	{
		lightdata[i * 3 + 0] = 80;
		lightdata[i * 3 + 1] = 80;
		lightdata[i * 3 + 2] = 80;
	}
	/* Surface 0 (page 0, 2x2): +x -> (255, 128, 128, 255) */
	for (i = 0; i < 4; i++) { deluxdata[i * 3 + 0] = 255; deluxdata[i * 3 + 1] = 128; deluxdata[i * 3 + 2] = 128; }
	/* Surface 1 (page 1, 2x2): ericw +y -> shader -v -> (128, 0, 128, 255) */
	for (i = 4; i < 8; i++) { deluxdata[i * 3 + 0] = 128; deluxdata[i * 3 + 1] = 255; deluxdata[i * 3 + 2] = 128; }
	/* Surface 2 (page 2, 2x2): +z -> (128, 128, 255, 255) */
	for (i = 8; i < 12; i++) { deluxdata[i * 3 + 0] = 128; deluxdata[i * 3 + 1] = 128; deluxdata[i * 3 + 2] = 255; }

	memset (surfs, 0, sizeof(surfs));
	for (i = 0; i < 3; i++)
	{
		surfs[i].extents[0] = 16;
		surfs[i].extents[1] = 16;
		surfs[i].light_s = 4;
		surfs[i].light_t = 4;
		surfs[i].lightmaptexturenum = i;
		surfs[i].styles[0] = 0;
		surfs[i].styles[1] = 255;
		surfs[i].samples = lightdata + i * 4 * 3;
	}
	/* Surface 3: tiled (sky) with bogus coords — must be skipped */
	surfs[3].flags = SURF_DRAWTILED;
	surfs[3].lightmaptexturenum = 99;
	surfs[3].light_s = -50;
	/* Surface 4: no samples on page 0 at (10, 4) -> alpha 0 */
	surfs[4].extents[0] = 0;
	surfs[4].extents[1] = 0;
	surfs[4].light_s = 10;
	surfs[4].light_t = 4;
	surfs[4].lightmaptexturenum = 0;
	surfs[4].styles[0] = 0;
	surfs[4].styles[1] = 255;
	surfs[4].samples = NULL;

	memset (&world, 0, sizeof(world));
	strcpy (world.name, "maps/test.bsp");
	world.type = mod_brush;
	world.numsurfaces = 5;
	world.surfaces = surfs;
	world.lightdata = lightdata;
	world.deluxdata = deluxdata;

	memset (&nodlx_surf, 0, sizeof(nodlx_surf));
	nodlx_surf.extents[0] = 0;
	nodlx_surf.extents[1] = 0;
	nodlx_surf.light_s = 10;
	nodlx_surf.light_t = 10;
	nodlx_surf.lightmaptexturenum = 1;
	nodlx_surf.styles[0] = 0;
	nodlx_surf.styles[1] = 255;
	nodlx_surf.samples = lightdata;

	memset (&bmod, 0, sizeof(bmod));
	strcpy (bmod.name, "maps/b_door.bsp");
	bmod.type = mod_brush;
	bmod.numsurfaces = 1;
	bmod.surfaces = &nodlx_surf;
	bmod.lightdata = lightdata;
	bmod.deluxdata = NULL;

	cl.worldmodel = &world;
	cl.model_precache[1] = &world;
	cl.model_precache[2] = &bmod;

	/* --- 1. Per-page mode (gl_lmatlas 0): lm_atlas_texture == 0, 3 pages --- */
	lm_atlas_texture = 0;
	lm_atlas_height = 0;
	lm_pages_used = 3;
	LM_BuildDeluxemap ();
	CHECK (lm_deluxe_texture == 0, "per-page mode must not allocate lm_deluxe_texture");
	CHECK (lm_deluxe_pages == 3, "per-page mode must allocate 3 pages, got %d", lm_deluxe_pages);
	CHECK (count_live_tex () == 3, "expected 3 live textures, got %d", count_live_tex ());
	for (i = 0; i < 3; i++)
	{
		const mock_tex_t *t = &mock_tex[lm_deluxe_pages_tex[i]];
		CHECK (t->live && t->w == BLOCK_WIDTH && t->h == BLOCK_HEIGHT, "page %d dims", i);
		CHECK (t->internalfmt == GL_RGBA8, "page %d must be GL_RGBA8 even under HDR lightmaps", i);
		CHECK (t->filter_min == GL_LINEAR && t->filter_mag == GL_LINEAR && t->wrap == GL_CLAMP_TO_EDGE,
		       "page %d sampler state", i);
	}
	/* Interior + gutter + background checks on each page */
	check_px (&mock_tex[lm_deluxe_pages_tex[0]], 4, 4, 255, 128, 128, 255, "page0 interior");
	check_px (&mock_tex[lm_deluxe_pages_tex[0]], 2, 2, 255, 128, 128, 255, "page0 gutter TL");
	check_px (&mock_tex[lm_deluxe_pages_tex[0]], 7, 7, 255, 128, 128, 255, "page0 gutter BR");
	check_px (&mock_tex[lm_deluxe_pages_tex[0]], 0, 0, 128, 128, 255, 0, "page0 bg");
	check_px (&mock_tex[lm_deluxe_pages_tex[0]], 10, 4, 128, 128, 255, 0, "page0 no-samples");
	check_px (&mock_tex[lm_deluxe_pages_tex[1]], 4, 4, 128, 0, 128, 255, "page1 interior");
	check_px (&mock_tex[lm_deluxe_pages_tex[1]], 2, 2, 128, 0, 128, 255, "page1 gutter");
	check_px (&mock_tex[lm_deluxe_pages_tex[1]], 10, 10, 128, 128, 255, 0, "page1 no-deluxdata model");
	check_px (&mock_tex[lm_deluxe_pages_tex[2]], 4, 4, 128, 128, 255, 255, "page2 interior");

	/* Frame setup in per-page mode: binds page 0 initially and enables u_deluxe */
	memset (slot_bound, 0, sizeof(slot_bound));
	memset (slot_binds, 0, sizeof(slot_binds));
	r_deluxemapping.integer = 1;
	R_LightStyles_FrameSetup ();
	CHECK (last_lmstyles[2] == 1.0f, "per-page FrameSetup must enable u_deluxe");
	CHECK (slot_bound[DELUXEMAP_TMU] == lm_deluxe_pages_tex[0] && slot_binds[DELUXEMAP_TMU] == 1,
	       "per-page FrameSetup must bind page 0 to DELUXEMAP_TMU");

	/* Per-surface binds switch DELUXEMAP_TMU to matching page */
	for (i = 0; i < 3; i++)
	{
		LM_BindSurfaceMaps (&surfs[i]);
		CHECK (slot_bound[1] == lightmap_textures[i], "slot 1 page %d", i);
		CHECK (slot_bound[DELUXEMAP_TMU] == lm_deluxe_pages_tex[i], "deluxe slot page %d", i);
	}

	/* Out-of-range page must not read past lm_deluxe_pages_tex */
	{
		msurface_t oob = surfs[0];
		int prev_binds = slot_binds[DELUXEMAP_TMU];
		oob.lightmaptexturenum = 3;
		LM_BindSurfaceMaps (&oob);
		CHECK (slot_binds[DELUXEMAP_TMU] == prev_binds, "oob page must not bind deluxemap");
	}

	/* r_deluxemapping 0 disables both FrameSetup and per-surface deluxe binds */
	memset (slot_bound, 0, sizeof(slot_bound));
	memset (slot_binds, 0, sizeof(slot_binds));
	r_deluxemapping.integer = 0;
	R_LightStyles_FrameSetup ();
	CHECK (last_lmstyles[2] == 0.0f, "r_deluxemapping 0 must disable u_deluxe");
	CHECK (slot_binds[DELUXEMAP_TMU] == 0, "r_deluxemapping 0 must not bind DELUXEMAP_TMU");
	LM_BindSurfaceMaps (&surfs[1]);
	CHECK (slot_bound[1] == lightmap_textures[1] && slot_binds[DELUXEMAP_TMU] == 0,
	       "r_deluxemapping 0 must skip per-page deluxemap bind");

	/* --- 2. Transition per-page -> atlas: old pages deleted, single atlas built --- */
	r_deluxemapping.integer = 1;
	lm_atlas_texture = 55;
	lm_atlas_height = 2 * BLOCK_HEIGHT;
	LM_BuildDeluxemap ();
	CHECK (lm_deluxe_pages == 0 && lm_deluxe_texture != 0, "atlas mode replaces pages");
	CHECK (count_live_tex () == 1, "old per-page textures must be deleted, live=%d", count_live_tex ());
	check_px (&mock_tex[lm_deluxe_texture], 4, 4, 255, 128, 128, 255, "atlas page0");
	check_px (&mock_tex[lm_deluxe_texture], BLOCK_WIDTH + 4, 4, 128, 0, 128, 255, "atlas page1");
	check_px (&mock_tex[lm_deluxe_texture], 4, BLOCK_HEIGHT + 4, 128, 128, 255, 255, "atlas page2");
	memset (slot_bound, 0, sizeof(slot_bound));
	memset (slot_binds, 0, sizeof(slot_binds));
	R_LightStyles_FrameSetup ();
	CHECK (last_lmstyles[2] == 1.0f && slot_bound[DELUXEMAP_TMU] == lm_deluxe_texture,
	       "atlas FrameSetup must bind lm_deluxe_texture");
	LM_BindSurfaceMaps (&surfs[1]);
	CHECK (slot_bound[1] == lm_atlas_texture && slot_binds[DELUXEMAP_TMU] == 1,
	       "atlas LM_BindSurfaceMaps must bind atlas and not rebind DELUXEMAP_TMU");

	/* Stale lm_deluxe_texture with lm_atlas_texture == 0 must NOT enable deluxe */
	lm_atlas_texture = 0;
	R_LightStyles_FrameSetup ();
	CHECK (last_lmstyles[2] == 0.0f, "atlas deluxemap must not be read when lm_atlas_texture == 0");

	/* --- 3. Map without deluxemap: frees previous textures, allocates nothing --- */
	world.deluxdata = NULL;
	LM_BuildDeluxemap ();
	CHECK (lm_deluxe_texture == 0 && lm_deluxe_pages == 0 && count_live_tex () == 0,
	       "no-deluxemap map must leave 0 live textures");
	R_LightStyles_FrameSetup ();
	CHECK (last_lmstyles[2] == 0.0f, "no-deluxemap map must set u_deluxe = 0");

	/* --- 4. Per-page error & bounds paths clean up cleanly --- */
	world.deluxdata = deluxdata;
	/* 4a: lm_pages_used == 0 -> no allocation */
	lm_pages_used = 0;
	LM_BuildDeluxemap ();
	CHECK (lm_deluxe_pages == 0 && count_live_tex () == 0, "0 pages allocates nothing");
	/* 4b: surface page >= lm_pages_used -> outside, cleaned up */
	lm_pages_used = 2;	/* surfs[2] is on page 2 -> out of range! */
	LM_BuildDeluxemap ();
	CHECK (lm_deluxe_pages == 0 && count_live_tex () == 0, "oob page cleaned up");
	/* 4c: surface rect spills past BLOCK_WIDTH -> outside, cleaned up */
	lm_pages_used = 3;
	surfs[0].light_s = BLOCK_WIDTH - 2;
	LM_BuildDeluxemap ();
	CHECK (lm_deluxe_pages == 0 && count_live_tex () == 0, "oob rect cleaned up");
	surfs[0].light_s = 4;
	/* 4d: driver GL error during upload -> cleaned up */
	fail_next_upload = GL_OUT_OF_MEMORY;
	LM_BuildDeluxemap ();
	CHECK (lm_deluxe_pages == 0 && count_live_tex () == 0, "driver error cleaned up");

	LM_DeleteDeluxemap ();
	CHECK (count_live_tex () == 0, "final cleanup");
	if (!fails)
		printf ("ok\n");
	return fails != 0;
}
"""


def check_pages(cc, td, texts):
    r, h = texts[RSURF], texts[GLMODH]
    lm = h[h.index("typedef struct msurflm_s"):h.index("typedef struct msurface_s")]
    macros = "\n".join(line for line in h.splitlines() if line.startswith("#define SURF_LM"))
    src = (PAGES_SHIM.replace("@MSURFLM@", lm).replace("@MACROS@", macros)
           + block(r, "static void LM_FillGutterBpp (", RSURF) + "\n"
           + block(r, "static void LM_BindSurfaceMaps (", RSURF) + "\n"
           + block(r, "static void LM_DeleteDeluxemap (", RSURF) + "\n"
           + block(r, "static void LM_BuildDeluxemapBlock (", RSURF) + "\n"
           + block(r, "static void LM_BuildDeluxemap (", RSURF) + "\n"
           + block(r, "void R_LightStyles_FrameSetup (", RSURF) + "\n"
           + PAGES_DRIVER)
    exe = build(cc, td, "deluxe_pages", src)
    out = execute(exe, "", "deluxemap atlas + per-page build/bind under ASan")
    expect("ok" in out, "deluxe_pages did not print ok:\n" + out)


# ---------------------------------------------------------------------------
# pins

def body(text, sig, where):
    return block(text, sig, where)


def check_pins(texts):
    m = texts[MATERIAL]
    expect("const vec3 MAT_LIGHTDIR = vec3(-0.35, -0.35, 0.868);" in m,
           "material.inc: MAT_LIGHTDIR changed, and with it every map without a deluxemap")
    fixed = re.search(r"highp vec3 WorldFixedLightDir\(bool useORM\) \{\s*return useORM \? normalize\(MAT_LIGHTDIR\) "
                      r": MAT_LIGHTDIR;\s*\}", m)
    expect(fixed, "material.inc: WorldFixedLightDir must be the direction MaterialShade always passed")
    expect(re.search(r"highp vec4 MaterialShade\(sampler2D normtex, sampler2D surfaceTex, highp vec2 uv, highp vec2 fuv,"
                     r"\s*highp vec3 p, vec3 params, bool useORM, vec3 albedo\) \{\s*return MaterialShadeLt\(normtex, "
                     r"surfaceTex, uv, fuv, p, WorldFixedLightDir\(useORM\),\s*params, useORM, albedo\);\s*\}", m),
           "material.inc: MaterialShade must be MaterialShadeLt with the fixed direction")
    expect(re.search(r"highp vec4 MaterialShadeLt\([^)]*\) \{\s*return MaterialShadeCore\(normtex, surfaceTex, uv, "
                     r"MaterialFrame\(p, fuv\), p, Lt,\s*params, useORM, albedo\);\s*\}", m),
           "material.inc: MaterialShadeLt must hand Lt to the core in the surface's own frame")
    wl = re.search(r"highp vec3 WorldLightDir\(sampler2D deluxemap, highp vec2 lmuv, bool useORM\) \{(.*?)\n\}", m, re.S)
    expect(wl, "material.inc: no WorldLightDir")
    expect(re.fullmatch(r"\s*vec4 d = texture\(deluxemap, lmuv\);\s*if \(d\.a > 0\.5\) return "
                        r"MaterialUnit\(d\.rgb \* 2\.0 - 1\.0\);\s*return WorldFixedLightDir\(useORM\);\s*",
                        wl.group(1)),
           "material.inc: WorldLightDir must use the deluxemap only on a face with a direction (alpha), decode "
           "(d + 1) / 2, and otherwise be the fixed direction")
    # Without the switch the stage makes the very call it made before, so the
    # compiler folds the constant direction as it did: on -gpu (Vulkan, NVIDIA)
    # a run-time choice of the same vector moved a pixel by one level.
    call = ("        highp vec4 m;\n%s"
            "        if (u_deluxe > 0.5)\n"
            "            m = MaterialShadeLt(u_texture3, u_texture4, %s, %s, v_eyepos,\n"
            "                                WorldLightDir(u_deluxemap, lmuv, useORM),\n"
            "                                u_material, useORM, tex.rgb);\n"
            "        else\n%s"
            "            m = MaterialShade(u_texture3, u_texture4, %s, %s,\n"
            "                              v_eyepos, u_material, useORM, tex.rgb);")
    o = texts[SOPAQUE]
    expect(call % ("", "tc", "stc", "", "tc", "stc") in o,
           "sworld_opaque_frag: the deluxemap's direction while u_deluxe is set, MaterialShade's own call otherwise")
    expect(re.search(r"#ifdef TEXEFF\s*\nFRAG_TEX\(14\) uniform sampler2D u_deluxemap;\s*\n#else\s*\n"
                     r"FRAG_TEX\(12\) uniform sampler2D u_deluxemap;\s*\n#endif", o),
           "sworld_opaque_frag: u_deluxemap must follow the sun's cascades: 14 under TEXEFF, 12 without")
    w = texts[SWORLD]
    expect(re.search(r"#ifndef OIT\s*\n#define DELUXEMAP\s*\n#if defined\(TEXEFF\)\s*\nFRAG_TEX\(14\) uniform sampler2D "
                     r"u_deluxemap;\s*\n#elif defined\(WATER_REFLECTION\)\s*\nFRAG_TEX\(13\) uniform sampler2D u_deluxemap;"
                     r"\s*\n#else\s*\nFRAG_TEX\(12\) uniform sampler2D u_deluxemap;\s*\n#endif\s*\n#endif", w),
           "sworld_frag: u_deluxemap only without OIT, after the sun's cascades (14 TEXEFF, 13 water, 12 plain)")
    expect(call % ("#ifdef DELUXEMAP\n", "uv", "suv", "#endif\n", "uv", "suv") in w,
           "sworld_frag: the deluxemap's direction under DELUXEMAP while u_deluxe is set, MaterialShade's own "
           "call otherwise")
    expect("#define u_deluxe        u_wflmstyles.z" in texts[WORLDINC], "world.inc: u_deluxe must be lmstyles.z")
    expect("RU_Set4 (worldframe.lmstyles, on, shift, deluxe, 0.0f);" in texts[UNIFC],
           "gl_uniforms.c: R_SetWorldLMStyles must put the deluxemap switch in lmstyles.z")

    r = texts[RSURF]
    fs = body(r, "void R_LightStyles_FrameSetup (", RSURF)
    expect("deluxe = r_deluxemapping.integer &&\n"
           "\t\t((lm_atlas_texture && lm_deluxe_texture) ||\n"
           "\t\t (!lm_atlas_texture && lm_deluxe_pages > 0));\n"
           "\tif (deluxe)\n"
           "\t\tR_BindTextureSlot (DELUXEMAP_TMU, lm_atlas_texture ?\n"
           "\t\t\tlm_deluxe_texture : lm_deluxe_pages_tex[0]);" in fs,
           "R_LightStyles_FrameSetup: deluxemap is enabled for atlas or per-page mode when r_deluxemapping is on, "
           "and bound at DELUXEMAP_TMU (atlas texture or page 0)")
    expect("gl_overbright.integer ? 1.0f : 2.0f,\n\t\t\t    deluxe ? 1.0f : 0.0f);" in fs,
           "R_LightStyles_FrameSetup: the switch must reach the world frame")
    bl = body(r, "void GL_BuildLightmaps (", RSURF)
    expect("\tif (atlas_ok)\n\t{\n\t\tLM_SettleStyleLayers ();\n\t}\n\telse\n\t{" in bl and
           "lm_atlas_texture = 0;\n\t\t\tR_ResetTextureBindings ();\n\t\t}\n\t}\n\tLM_BuildDeluxemap ();" in bl,
           "GL_BuildLightmaps: LM_BuildDeluxemap must run for both atlas and per-page builds after lm_atlas_texture settles")
    expect("LM_DeleteDeluxemap ();" in body(r, "void R_FreeWorldVBO (", RSURF),
           "R_FreeWorldVBO: the deluxemap goes with the lightmap atlas / pages")
    bd = body(r, "static void LM_BuildDeluxemap (", RSURF)
    expect("dir = (m->deluxdata && surf->samples) ?\n\t\t\t\tm->deluxdata + (surf->samples - m->lightdata) : NULL;" in bd,
           "LM_BuildDeluxemap: a face's directions sit at its samples' index in deluxdata")
    expect("if (page < 0 || x0 < 0 || y0 < 0 || x0 + w > LM_ATLAS_WIDTH || y0 + h > lm_atlas_height)" in bd and
           "if (page < 0 || page >= lm_pages_used ||\n\t\t\t\t    x0 < 0 || y0 < 0 || x0 + w > BLOCK_WIDTH || y0 + h > BLOCK_HEIGHT)" in bd,
           "LM_BuildDeluxemap: rects outside the atlas or lightmap page must not be written")
    expect("if (!any)\n\t\treturn;" in bd,
           "LM_BuildDeluxemap: nothing to build for a map with no deluxemap")
    expect("R_TexImage2D (GL_TEXTURE_2D, lm_deluxe_pages_tex[i], 0, GL_RGBA8," in bd,
           "LM_BuildDeluxemap: per-page deluxemaps must upload GL_RGBA8, independent of HDR lightmaps")
    for fn in ("void R_LitWaterBindTextures (", "static void R_RenderBrushPolys (", "void R_RenderBrushPolyMTex ("):
        expect("LM_BindSurfaceMaps (fa);" in body(r, fn, RSURF),
               "%s: per-page lightmap bind site must bind matching deluxemap via LM_BindSurfaceMaps" % fn)
    expect("(!lm_atlas_texture && s->lightmaptexturenum != first->lightmaptexturenum)" in
           body(r, "static int R_BrushRunLength (", RSURF),
           "R_BrushRunLength: per-page brush batching must split when lightmaptexturenum changes")

    expect("byte\t\t*deluxdata;" in texts[GLMODH], "gl_model.h: qmodel_t has no deluxdata")

    sc, sh = texts[SHADERC], texts[SHADERH]
    expect('R_ProgramSamplerUnit (p->program, p->u_deluxemap, "u_deluxemap", DELUXEMAP_TMU);' in sc and
           'p->u_deluxemap       = R_ProgramSamplerLoc (p->program, "u_deluxemap");' in sc,
           "gl_shader.c: u_deluxemap must be looked up and put on DELUXEMAP_TMU")
    units = {}
    for name, val in re.findall(r"#define\s+(\w+_TMU(?:_\w+)?)\s+(\d+)", sh + read("engine/h2shared/gl_shadow.h")
                                + read("engine/h2shared/gl_texteff.h") + read("engine/h2shared/gl_envmap.h")
                                + read("engine/h2shared/gl_lightcluster.h")):
        units[name] = int(val)
    dl = units.get("DELUXEMAP_TMU")
    cap = re.search(r"#define\s+RT_MAX_TEXTURE_UNITS\s+(\d+)", texts[TEXBINDH])
    expect(dl is not None and cap and dl < int(cap.group(1)),
           "DELUXEMAP_TMU must be a texture unit below RT_MAX_TEXTURE_UNITS")
    lm0 = units.get("LMSTYLE_TMU", -9)
    taken = {v for k, v in units.items() if k != "DELUXEMAP_TMU"} | set(range(0, 5)) | {lm0 + 1, lm0 + 2}
    expect(dl not in taken, "DELUXEMAP_TMU %s shares a unit with another sampler's" % dl)

    expect('cvar_t\tr_deluxemapping = {"r_deluxemapping", "1", CVAR_ARCHIVE};' in texts[RMAIN] and
           "Cvar_RegisterVariable (&r_deluxemapping);" in texts[RMISC],
           "r_deluxemapping must be registered, default 1")
    u = texts[USAGE]
    expect("r_deluxemapping" in u and "LIGHTINGDIR" in u and ".lux" in u, "USAGE.md: deluxemaps are not documented")
    expect("python3 tools/test_deluxemaps.py" in texts[EXTENDED], "extended.yml does not run this test")


# ---------------------------------------------------------------------------

PARTS = [
    ("loader", (BSPX, BSPXH, GLMOD, TEXTURE), check_loader),
    ("atlas", (RSURF, GLMODH), check_atlas),
    ("pages", (RSURF, GLMODH), check_pages),
]


def run_all(cc, td, texts, base=None):
    check_pins(texts)
    for _, files, fn in PARTS:
        if base is not None and all(texts[f] == base[f] for f in files):
            continue
        fn(cc, td, texts)


MUTANTS = [
    # gl_model.c Mod_LoadDeluxemap
    (GLMOD, "loader: .dlit first", '"%s.lux", "luxs/%s.lux", "%s.dlit"', '"%s.dlit", "luxs/%s.lux", "%s.lux"'),
    (GLMOD, "loader: luxs/ keeps the path", "			    i == 1 ? COM_SkipPath (base) : base);", "			    base);"),
    (TEXTURE, "loader: any size", "(expected as i64).checked_mul(3) != Some((size - 8) as i64)",
     "((size - 8) as i64) < expected as i64 * 3"),
    (GLMOD, "loader: white-lump size", "	want = mod_lightsamples * 3;", "	want = mod_lightsamples;"),
    (TEXTURE, "loader: short header accepted", "if size < 8 {\n        result.status = 2;", "if size < 8 {"),
    (TEXTURE, "loader: any magic", 'if !header.starts_with(b"QLIT")', "if false"),
    (TEXTURE, "loader: any version", "if result.version != 1", "if false"),
    (TEXTURE, "loader: a lower gamedir counts", "if path < map_path", "if false"),
    (GLMOD, "loader: header kept", "			loadmodel->deluxdata = data + 8;", "			loadmodel->deluxdata = data;"),
    (GLMOD, "loader: rejected file kept on the hunk", "		Hunk_FreeToLowMark (mark);\n	}\n\n	lump", "	}\n\n	lump"),
    (GLMOD, "loader: lump any size", "	if (size != want)\n	{\n		Con_Printf (\"%s: BSPX LIGHTINGDIR",
     "	if (size < want)\n	{\n		Con_Printf (\"%s: BSPX LIGHTINGDIR"),
    (GLMOD, "loader: no lighting still loads", "	if (!loadmodel->lightdata || mod_lightsamples <= 0)\n		return;",
     "	if (mod_lightsamples <= 0)\n		return;"),
    (GLMOD, "loader: stale pointer survives", "	loadmodel->deluxdata = NULL;\n	if (!loadmodel->lightdata", "	if (!loadmodel->lightdata"),
    (GLMOD, "loader: a file stops the search", "		Hunk_FreeToLowMark (mark);\n	}\n\n	lump", "		Hunk_FreeToLowMark (mark);\n		return;\n	}\n\n	lump"),
    # gl_rsurf.c LM_BuildDeluxemapBlock
    (RSURF, "atlas: no y flip", "			v[1] = (float) -sum[1];", "			v[1] = (float) sum[1];"),
    (RSURF, "atlas: x flipped", "			v[0] = (float) sum[0];", "			v[0] = (float) -sum[0];"),
    (RSURF, "atlas: unweighted", "				const int	w = s[0] + s[1] + s[2];", "				const int	w = 1;"),
    (RSURF, "atlas: FTEQW's 127", "					sum[k] += w * (d[k] - 128);", "					sum[k] += w * (d[k] - 127);"),
    (RSURF, "atlas: styles past 255", "			for (map = 0; map < MAXLIGHTMAPS && surf->styles[map] != 255; map++)\n			{\n				const byte	*s",
     "			for (map = 0; map < MAXLIGHTMAPS; map++)\n			{\n				const byte	*s"),
    (RSURF, "atlas: first style only", "				const byte	*s = lm + (map * size + n) * 3;\n				const byte	*d = dir + (map * size + n) * 3;",
     "				const byte	*s = lm + n * 3;\n				const byte	*d = dir + n * 3;"),
    (RSURF, "atlas: dark luxel along the texture", "				v[0] = v[1] = 0.0f;\n				v[2] = 1.0f;", "				v[0] = 1.0f; v[1] = 0.0f;\n				v[2] = 0.0f;"),
    (RSURF, "atlas: encoded at 128", "				int	b = (int) floorf ((v[k] + 1.0f) * 127.5f + 0.5f);",
     "				int	b = (int) floorf ((v[k] + 1.0f) * 128.0f);"),
    (RSURF, "atlas: no direction claims one", "				dest[2] = 255;\n				dest[3] = 0;\n				continue;",
     "				dest[2] = 255;\n				dest[3] = 255;\n				continue;"),
    (RSURF, "atlas: no gutter", "			dest[3] = 255;\n		}\n	}\n	LM_FillGutterBpp (block, stride, smax, tmax, 4);", "			dest[3] = 255;\n		}\n	}"),
    (RSURF, "atlas: not normalised", "				len = 1.0f / sqrtf (len);", "				len = 1.0f / 765.0f / 128.0f;"),
    (RSURF, "atlas: faces with no samples read", "	const byte	*lm = dir ? surf->samples : NULL;", "	const byte	*lm = surf->samples;"),
    # gl_rsurf.c wiring (atlas + per-page gl_lmatlas 0)
    (RSURF, "wiring: r_deluxemapping ignored",
     "\tdeluxe = r_deluxemapping.integer &&\n\t\t((lm_atlas_texture && lm_deluxe_texture) ||\n\t\t (!lm_atlas_texture && lm_deluxe_pages > 0));",
     "\tdeluxe = (lm_atlas_texture && lm_deluxe_texture) || (!lm_atlas_texture && lm_deluxe_pages > 0);"),
    (RSURF, "wiring: atlas deluxe read without lightmap atlas",
     "\t\t((lm_atlas_texture && lm_deluxe_texture) ||",
     "\t\t((lm_deluxe_texture) ||"),
    (RSURF, "wiring: per-page deluxe ignored in frame setup",
     "\t\t (!lm_atlas_texture && lm_deluxe_pages > 0));",
     "\t\t false);"),
    (RSURF, "wiring: not bound in frame setup",
     "\tif (deluxe)\n\t\tR_BindTextureSlot (DELUXEMAP_TMU, lm_atlas_texture ?\n\t\t\tlm_deluxe_texture : lm_deluxe_pages_tex[0]);\n",
     ""),
    (RSURF, "wiring: per-page frame setup binds atlas tex",
     "\t\tR_BindTextureSlot (DELUXEMAP_TMU, lm_atlas_texture ?\n\t\t\tlm_deluxe_texture : lm_deluxe_pages_tex[0]);",
     "\t\tR_BindTextureSlot (DELUXEMAP_TMU, lm_deluxe_texture);"),
    (RSURF, "wiring: switch never set", "			    deluxe ? 1.0f : 0.0f);", "			    0.0f);"),
    (RSURF, "wiring: never built",
     "\t\t\tR_ResetTextureBindings ();\n\t\t}\n\t}\n\tLM_BuildDeluxemap ();",
     "\t\t\tR_ResetTextureBindings ();\n\t\t}\n\t}"),
    (RSURF, "wiring: kept after the world VBO", "	LM_DeleteStyleLayers ();\n	LM_DeleteDeluxemap ();\n	lm_atlas_enabled = false;",
     "	LM_DeleteStyleLayers ();\n	lm_atlas_enabled = false;"),
    (RSURF, "wiring: per-page delete skipped",
     "\tif (lm_deluxe_pages > 0)\n\t{\n\t\tR_DeleteTextures (lm_deluxe_pages, lm_deluxe_pages_tex);",
     "\tif (0)\n\t{\n\t\tR_DeleteTextures (lm_deluxe_pages, lm_deluxe_pages_tex);"),
    (RSURF, "wiring: per-page uses HDR internalformat",
     "R_TexImage2D (GL_TEXTURE_2D, lm_deluxe_pages_tex[i], 0, GL_RGBA8,",
     "R_TexImage2D (GL_TEXTURE_2D, lm_deluxe_pages_tex[i], 0, lightmap_internalformat,"),
    (RSURF, "wiring: per-page skips page bounds check",
     "\t\t\t\tif (page < 0 || page >= lm_pages_used ||",
     "\t\t\t\tif (page < 0 ||"),
    (RSURF, "wiring: per-page binds page 0 instead of face page",
     "\t\t\tR_BindTextureSlot (DELUXEMAP_TMU, lm_deluxe_pages_tex[page]);",
     "\t\t\tR_BindTextureSlot (DELUXEMAP_TMU, lm_deluxe_pages_tex[0]);"),
    (RSURF, "wiring: per-page bind ignores r_deluxemapping",
     "\t\tif (lm_deluxe_pages > 0 && r_deluxemapping.integer &&",
     "\t\tif (lm_deluxe_pages > 0 &&"),
    (RSURF, "wiring: lit water skips per-page deluxe bind",
     "\tconst texture_t *t = fa->texinfo->texture;\n\n\tLM_BindSurfaceMaps (fa);",
     "\tconst texture_t *t = fa->texinfo->texture;\n\n\tR_BindTextureSlot (1, lm_atlas_texture ? lm_atlas_texture : lightmap_textures[fa->lightmaptexturenum]);"),
    (RSURF, "wiring: brush polys skips per-page deluxe bind",
     "\t\tLM_BindSurfaceMaps (fa);\n\n\t\tif (fa->flags & SURF_UNDERWATER)\n\t\t\tDrawGLWaterPolyMTexLM (fa->polys);\n\t\telse\n\t\t\tDrawGLPoly (faces, count, true);",
     "\t\tR_BindTextureSlot (1, lm_atlas_texture ? lm_atlas_texture : lightmap_textures[fa->lightmaptexturenum]);\n\n\t\tif (fa->flags & SURF_UNDERWATER)\n\t\t\tDrawGLWaterPolyMTexLM (fa->polys);\n\t\telse\n\t\t\tDrawGLPoly (faces, count, true);"),
    (RSURF, "wiring: brush mtex skips per-page deluxe bind",
     "\t\t\tLM_BindSurfaceMaps (fa);\n\n\t\t\tif (fa->flags & SURF_UNDERWATER)\n\t\t\t\tDrawGLWaterPolyMTexLM (fa->polys);\n\t\t\telse\n\t\t\t\tDrawGLPoly (&fa, 1, true);",
     "\t\t\tR_BindTextureSlot (1, lm_atlas_texture ? lm_atlas_texture : lightmap_textures[fa->lightmaptexturenum]);\n\n\t\t\tif (fa->flags & SURF_UNDERWATER)\n\t\t\t\tDrawGLWaterPolyMTexLM (fa->polys);\n\t\t\telse\n\t\t\t\tDrawGLPoly (&fa, 1, true);"),
    (RSURF, "wiring: directions at the lighting's address", "				m->deluxdata + (surf->samples - m->lightdata) : NULL;",
     "				surf->samples : NULL;"),
    # shaders
    (MATERIAL, "shader: a face with no direction uses it", "    if (d.a > 0.5) return MaterialUnit", "    if (true) return MaterialUnit"),
    (MATERIAL, "shader: decoded as 0..1", "MaterialUnit(d.rgb * 2.0 - 1.0)", "MaterialUnit(d.rgb)"),
    (MATERIAL, "shader: fixed direction unnormalised for ORM", "    return useORM ? normalize(MAT_LIGHTDIR) : MAT_LIGHTDIR;",
     "    return MAT_LIGHTDIR;"),
    (SWORLD, "shader: deluxemap in the OIT twin", "#ifndef OIT\n#define DELUXEMAP", "#if 1\n#define DELUXEMAP"),
    (SWORLD, "shader: world stage keeps the fixed direction", "WorldLightDir(u_deluxemap, lmuv, useORM)",
     "WorldFixedLightDir(useORM)"),
    (SWORLD, "shader: world stage reads it when off", "        if (u_deluxe > 0.5)\n            m = MaterialShadeLt(u_texture3, u_texture4, uv,",
     "        if (true)\n            m = MaterialShadeLt(u_texture3, u_texture4, uv,"),
    (SOPAQUE, "shader: opaque stage keeps the fixed direction", "WorldLightDir(u_deluxemap, lmuv, useORM)",
     "WorldFixedLightDir(useORM)"),
    (SOPAQUE, "shader: opaque fixed path through WorldLightDir", "            m = MaterialShade(u_texture3, u_texture4, tc, stc,\n                              v_eyepos, u_material, useORM, tex.rgb);",
     "            m = MaterialShadeLt(u_texture3, u_texture4, tc, stc, v_eyepos,\n                                WorldFixedLightDir(useORM), u_material, useORM, tex.rgb);"),
    (WORLDINC, "shader: u_deluxe from the wrong lane", "#define u_deluxe        u_wflmstyles.z", "#define u_deluxe        u_wflmstyles.w"),
    (UNIFC, "uniforms: switch dropped", "RU_Set4 (worldframe.lmstyles, on, shift, deluxe, 0.0f);",
     "RU_Set4 (worldframe.lmstyles, on, shift, 0.0f, deluxe);"),
    (SHADERH, "unit: shares the sun's", "#define DELUXEMAP_TMU		20", "#define DELUXEMAP_TMU		19"),
    (TEXBINDH, "unit: past the shadow", "#define RT_MAX_TEXTURE_UNITS	21", "#define RT_MAX_TEXTURE_UNITS	20"),
]


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: needs a C compiler")
    base = {f: read(f) for f in FILES}
    quick = "--quick" in sys.argv
    with tempfile.TemporaryDirectory() as td:
        try:
            run_all(cc, td, base)
        except Fail as f:
            sys.exit("FAIL: deluxemaps (#1304 L3):\n" + str(f))
        blind = []
        for rel, name, old, new in ([] if quick else MUTANTS):
            if base[rel].count(old) != 1:
                sys.exit("FAIL: mutant %r: anchor found %d times in %s, want 1" % (name, base[rel].count(old), rel))
            texts = dict(base)
            texts[rel] = base[rel].replace(old, new)
            try:
                run_all(cc, td, texts, base)
                blind.append(name)
            except Fail as f:
                if str(f).startswith("does not build"):
                    blind.append(name + " (does not build: " + str(f).split("\n", 2)[-1][:300] + ")")
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
    print("PASS deluxemaps (#1304 L3): .lux, luxs/, .dlit and LIGHTINGDIR are tried in FTEQW's order and taken only "
          "at exactly the lighting's length, never read past (ASan, 300 random cases against an oracle); each luxel's "
          "direction is its styles' brightness-weighted sum, in the shader's frame, with the face's edge in the "
          "gutter (300 random faces against an oracle); without a deluxemap the world shades with the fixed "
          "direction exactly as before; %d mutants caught" % (0 if quick else len(MUTANTS)))


if __name__ == "__main__":
    main()
