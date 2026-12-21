#!/usr/bin/env python3
"""BSPX LMSHIFT, LMOFFSET, LMSTYLE(16) and DECOUPLED_LM (#1304 L4).

The per-face lightmap lumps, read as FTEQW reads them (Ironwail reads none).
Four parts, each against the code as written:

  lumps     engine/h2shared/bspx.c's BSPX_LightmapLumps and BSPX_FaceLightmap,
            compiled alone under AddressSanitizer, each test BSP in a heap
            block of exactly its size and the lump under test last in it, so
            a read past a lump is a crash.  Against a Python oracle: each lump
            is taken only at exactly the size the face count makes it (a
            count times 40 is formed in 64 bits: a 40-byte lump does not pass
            for 2^29 + 1 faces); a wrong LMSHIFT drops LMOFFSET and the styles
            with it; LMSTYLE16 wins over LMSTYLE, and a bad LMSTYLE16 falls
            back to LMSTYLE; styles end at the first 255 (or 16-bit style
            above 254); DECOUPLED_LM wins over LMSHIFT and its 0xffffffff is
            no lightmap; 400 seeded random lump sets agree with the oracle.

  loader    gl_model.c's CalcSurfaceExtents, Mod_FaceSamples,
            Mod_SetupBSPXLightmaps, Mod_DecoupledGeometry and Mod_FaceLighting,
            lifted out and run on real face geometry: a map with no lumps
            measures and refuses an oversize face as before; LMSHIFT measures
            at its own grid (a face too wide at 16 units loads at 32), takes
            LMOFFSET and LMSTYLE, and a shift out of range, or a face too wide
            at its shift, falls back whole to the face's own lightmap;
            LMSHIFT 4 needs no geometry; DECOUPLED_LM keeps a lightmap of 1 to
            255 luxels on finite, non-zero axes, anything else falls back, and
            its 0xffffffff is no samples on a single luxel, however wide the
            face (not a fallback); a BSPX lightmap whose samples run past the
            data gets none.

  render    gl_rsurf.c's LM_SurfaceLightmapUV and R_AddDynamicLights lifted
            out: a vanilla face's UVs and dynamic light are what they were
            (oracles copied from before this change); an LMSHIFT 4 face and a
            DECOUPLED_LM face describing the vanilla lightmap match the
            vanilla face; an LMSHIFT 3 face and a DECOUPLED_LM face at 8 units
            match each other, put luxel i's centre at (light_s + i + 0.5) /
            BLOCK_WIDTH, and light brightest the luxel under the light.

  probe     engine/tests/lightprobe_test.c, built as extended.yml builds it,
            for gl_rlight.c's R_LightPointColor / InterpolateLightmap and
            gl_lightprobe.h's walk on LMSHIFT and DECOUPLED_LM faces.

and the wiring is pinned: no luxel count in the GL client is still
(extents >> 4) + 1, a tiled face drops its BSPX geometry, both face loaders
go through Mod_FaceLighting, the lumps are forgotten when the load ends.

Then every mutant in MUTANTS must fail one of them.

    python3 tools/test_bspx_lightmaps.py
"""
from pathlib import Path
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from test_bspx import base_bsp, block, Fail, ASAN_ENV  # noqa: E402

BSPXC = "engine/h2shared/bspx.c"
BSPXH = "engine/h2shared/bspx.h"
GLMOD = "engine/h2shared/gl_model.c"
GLMODH = "engine/h2shared/gl_model.h"
RSURF = "engine/hexen2/gl_rsurf.c"
RLIGHT = "engine/h2shared/gl_rlight.c"
PROBEH = "engine/h2shared/gl_lightprobe.h"
PROBET = "engine/tests/lightprobe_test.c"
USAGE = "USAGE.md"
EXTENDED = ".github/workflows/extended.yml"
FILES = (BSPXC, BSPXH, GLMOD, GLMODH, RSURF, RLIGHT, PROBEH, PROBET, USAGE, EXTENDED)


def read(rel):
    return (ROOT / rel).read_text()


def defn(text, sig, where):
    """The definition of sig, skipping prototypes however many lines they take."""
    i = text.find("\n" + sig)
    while i >= 0:
        semi, brace = text.find(";", i), text.find("{", i)
        if brace >= 0 and (semi < 0 or brace < semi):
            return block(text[i:], sig, where)
        i = text.find("\n" + sig, i + 1)
    raise Fail("%s: no definition of `%s`" % (where, sig))


def expect(cond, what):
    if not cond:
        raise Fail(what)


def run(cmd, what, env=None):
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    if r.returncode:
        raise Fail("%s (exit %d):\n%s%s" % (what, r.returncode, r.stdout[-1500:], r.stderr[-2000:]))
    return r.stdout


SAN = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]

# ---------------------------------------------------------------------------
# lumps: bspx.c on its own

LUMP_DRIVER = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bspx.h"

static unsigned rd (FILE *f)
{
	unsigned char	b[4];
	if (fread (b, 1, 4, f) != 4)
		exit (3);
	return b[0] | (b[1] << 8) | (b[2] << 16) | ((unsigned) b[3] << 24);
}

static void mono_faces (void)
{
	unsigned char data[16] = {0}, styles[4] = {0, 255, 255, 255};
	unsigned char offsets[4] = {4, 0, 0, 0}, shift = 4;
	unsigned char ids[] = {7, 0, 12, 0, 255, 255};
	const int extents[] = {32, 16}; /* 3 x 2 samples per style */
	bspx_lmlumps_t lm = {0};

	lm.offsets = offsets;
	lm.styles = ids;
	lm.stylebytes = 2;
	lm.stylesperface = 3;
	/* No native offset: the replacement ends exactly at the lump end. */
	if (BSPX_MonoSamples (&lm, 0, -1, styles, extents, data, 16) != data + 4 ||
	    styles[0] != 7 || styles[1] != 12 || styles[2] != 255)
		exit (10);
	styles[0] = 0;
	styles[1] = 255;
	lm.shifts = &shift;
	if (BSPX_MonoSamples (&lm, 0, 2, styles, extents, data, 15) != data + 2 ||
	    styles[0] != 0 || styles[1] != 255)
		exit (11);
	shift = 3;
	if (BSPX_MonoSamples (&lm, 0, 2, styles, extents, data, 16) != data + 2 ||
	    BSPX_MonoSamples (&lm, 0, -1, styles, extents, data, 16))
		exit (12);
	shift = 4;
	lm.decoupled = data;
	if (BSPX_MonoSamples (&lm, 0, 11, styles, extents, data, 16) ||
	    BSPX_MonoSamples (&lm, 0, 10, styles, extents, data, 16) != data + 10)
		exit (13);
	lm.decoupled = NULL;
	memset (offsets, 255, sizeof(offsets));
	if (BSPX_MonoSamples (&lm, 0, 2, styles, extents, data, 16))
		exit (14);
}

/* cases: count, then per case the face count, the file size and the file.
 * Per case: the mask, which lumps survived, and for a face count up to 64
 * what each face gets, its own lightofs being 1000 + its number. */
int main (int argc, char **argv)
{
	FILE	*f = fopen (argv[1], "rb");
	unsigned	n = rd (f), c;

	(void) argc;
	mono_faces ();
	for (c = 0; c < n; c++)
	{
		long	numfaces = (long) rd (f), size = (long) rd (f), face;
		unsigned char	*buf = malloc (size);
		int	lumps[30], mask;
		bspx_t	bx;
		bspx_lmlumps_t	lm;

		if (fread (buf, 1, size, f) != (size_t) size)
			return 2;
		memcpy (lumps, buf + 4, sizeof(lumps));
		if (BSPX_Setup (&bx, buf, size, lumps, 15) == BSPX_BAD)
			return 4;
		mask = BSPX_LightmapLumps (&bx, numfaces, &lm);
		printf ("mask %d %d %d %d %d %d %d\n", mask, !!lm.shifts, !!lm.offsets, !!lm.styles,
			lm.stylebytes, lm.stylesperface, !!lm.decoupled);
		for (face = 0; numfaces <= 64 && face < numfaces; face++)
		{
			bspx_facelm_t	fl;
			unsigned int	bits[8];
			int	k;

			BSPX_FaceLightmap (&lm, face, 1000 + (int) face, &fl);
			memcpy (bits, fl.vecs, sizeof(bits));
			printf ("%d %ld %d %d", fl.shift, (long) fl.lightofs, fl.size[0], fl.size[1]);
			for (k = 0; k < 8; k++)
				printf (" %08x", bits[k]);
			printf (" %d %d %d %d %d\n", fl.hasstyles, fl.styles[0], fl.styles[1], fl.styles[2], fl.styles[3]);
		}
		free (buf);
	}
	return 0;
}
"""


def lump_file(lumps):
    """A BSP with these BSPX lumps, in order: the last one's payload ends the file."""
    b = base_bsp()
    b.bspx = list(lumps)
    return b.write()


def oracle(lumps, numfaces):
    d = {}
    for name, data in lumps:     # the first of a name wins, and an empty one is none
        d.setdefault(name, data)
    d = {k: v for k, v in d.items() if v}
    mask = 0

    def sized(name, each):
        nonlocal mask
        p = d.get(name)
        if p is None:
            return None
        if numfaces <= 0 or len(p) != numfaces * each:
            mask |= {"LMSHIFT": 1, "LMOFFSET": 2, "DECOUPLED_LM": 8}[name]
            return None
        return p

    def styles(name, nbytes):
        nonlocal mask
        p = d.get(name)
        if p is None:
            return None, 0
        if numfaces <= 0 or len(p) % (numfaces * nbytes) or len(p) // (numfaces * nbytes) > 255:
            mask |= 4
            return None, 0
        return p, len(p) // (numfaces * nbytes)

    offsets = sized("LMOFFSET", 4)
    st, spf = styles("LMSTYLE16", 2)
    sb = 2 if st else 0
    if not st:
        st, spf = styles("LMSTYLE", 1)
        sb = 1 if st else 0
    shifts = sized("LMSHIFT", 1)
    if mask & 1:
        offsets, st, sb, spf = None, None, 0, 0
    dec = sized("DECOUPLED_LM", 40)
    head = (mask, int(bool(shifts)), int(bool(offsets)), int(bool(st)), sb, spf if st else 0, int(bool(dec)))
    faces = []
    for face in range(numfaces if numfaces <= 64 else 0):
        shift, ofs, size, bits = 4, 1000 + face, (0, 0), [0] * 8
        if dec:
            r = dec[face * 40:face * 40 + 40]
            size = struct.unpack_from("<HH", r, 0)
            o = struct.unpack_from("<I", r, 4)[0]
            shift, ofs = -1, (-1 if o == 0xFFFFFFFF else o)
            bits = list(struct.unpack_from("<8I", r, 8))
        else:
            if shifts:
                shift = shifts[face]
            if offsets:
                ofs = struct.unpack_from("<i", offsets, face * 4)[0]
        has, sty = 0, [0, 0, 0, 0]
        if st:
            has, ended = 1, False
            for i in range(4):
                v = 255
                if not ended and i < spf:
                    at = (face * spf + i) * sb
                    v = struct.unpack_from("<H", st, at)[0] if sb == 2 else st[at]
                if v >= 255:
                    v, ended = 255, True
                sty[i] = v
        faces.append((shift, ofs, size[0], size[1], bits, has, sty))
    return head, faces


def parse_lump_output(text, cases):
    lines = text.split("\n")
    k, out = 0, []
    for lumps, numfaces in cases:
        f = lines[k].split()
        k += 1
        head = tuple(int(x) for x in f[1:])
        faces = []
        for _ in range(numfaces if numfaces <= 64 else 0):
            g = lines[k].split()
            k += 1
            faces.append((int(g[0]), int(g[1]), int(g[2]), int(g[3]), [int(x, 16) for x in g[4:12]],
                          int(g[12]), [int(x) for x in g[13:17]]))
        out.append((head, faces))
    return out


def dec_row(w, h, ofs, vecs):
    return struct.pack("<HHI8f", w, h, ofs & 0xFFFFFFFF, *vecs)


def lump_cases():
    nf = 4
    sh = bytes([3, 4, 0, 9])
    of = struct.pack("<4i", 10, -1, 0x7fffffff, 20)
    s8 = bytes([0, 1, 255, 2, 5, 255, 255, 255, 255, 7, 8, 9, 1, 2, 3, 4])
    s16_2 = struct.pack("<8H", 0, 1, 0xffff, 3, 300, 2, 254, 255)
    s16_6 = struct.pack("<24H", *([1, 2, 3, 4, 5, 6] * 4))
    dec = (dec_row(10, 5, 7, [0.125, 0, 0, 1.5, 0, 0.125, 0, -2]) + dec_row(0, 0, 0xFFFFFFFF, [0] * 8) +
           dec_row(256, 1, 3, [float("nan")] * 8) + dec_row(1, 1, 0x80000000, [1, 2, 3, 4, 5, 6, 7, 8]))
    cases = [
        ([], nf),
        ([("LMSHIFT", sh), ("LMOFFSET", of), ("LMSTYLE", s8)], nf),
        ([("LMOFFSET", of), ("LMSTYLE", s8), ("LMSHIFT", sh)], nf),
        ([("LMSHIFT", sh + b"\0"), ("LMOFFSET", of), ("LMSTYLE", s8)], nf),   # bad shift drops all three
        ([("LMSHIFT", sh[:3]), ("LMOFFSET", of)], nf),
        ([("LMSHIFT", sh), ("LMOFFSET", of + b"\0")], nf),
        ([("LMSHIFT", sh), ("LMOFFSET", of[:12])], nf),
        ([("LMSHIFT", sh), ("LMSTYLE16", s16_2)], nf),
        ([("LMSHIFT", sh), ("LMSTYLE", s8), ("LMSTYLE16", s16_2)], nf),         # 16 wins
        ([("LMSHIFT", sh), ("LMSTYLE16", s16_2 + b"\0"), ("LMSTYLE", s8)], nf),  # bad 16, 8 taken
        ([("LMSHIFT", sh), ("LMSTYLE16", s16_6)], nf),                        # six a face, four used
        ([("LMSHIFT", sh), ("LMSTYLE", bytes([4, 5, 6, 7]))], nf),            # one a face
        ([("LMSHIFT", sh), ("LMSTYLE", bytes(nf * 256))], nf),                # 256 a face: refused
        ([("LMSHIFT", sh), ("LMSTYLE", bytes(nf * 3 + 1))], nf),
        ([("LMOFFSET", of)], nf),                                             # no LMSHIFT: still taken (FTEQW)
        ([("LMSTYLE", s8)], nf),
        ([("DECOUPLED_LM", dec)], nf),
        ([("LMSHIFT", sh), ("LMOFFSET", of), ("DECOUPLED_LM", dec)], nf),     # decoupled wins
        ([("LMSHIFT", sh), ("LMSTYLE", s8), ("DECOUPLED_LM", dec)], nf),      # styles apply to it too
        ([("DECOUPLED_LM", dec + b"\0")], nf),
        ([("DECOUPLED_LM", dec[:120])], nf),
        ([("DECOUPLED_LM", dec[:40])], 2 ** 29 + 1),                          # 40 * count wraps 32 bits
        ([("LMOFFSET", of)], 2 ** 30 + 1),                                    # 4 * count wraps 32 bits
        ([("LMSHIFT", sh)], 0),
        ([("LMSHIFT", sh), ("LMSHIFT", b"\0" * nf)], nf),                     # the first of a name
        ([("LMSHIFT", b""), ("LMSHIFT", sh)], nf),                            # an empty first one hides it
    ]
    # one face, each lump last in the file
    cases += [([("LMSHIFT", b"\x02"), ("LMOFFSET", b"\x05\0\0\0"), ("LMSTYLE16", b"\x03\0")], 1),
              ([("LMSTYLE16", b"\x03\0"), ("LMOFFSET", b"\x05\0\0\0"), ("LMSHIFT", b"\x02")], 1),
              ([("DECOUPLED_LM", dec[:40])], 1)]
    rng = random.Random(1304)
    names = ["LMSHIFT", "LMOFFSET", "LMSTYLE", "LMSTYLE16", "DECOUPLED_LM"]
    each = {"LMSHIFT": 1, "LMOFFSET": 4, "LMSTYLE": 1, "LMSTYLE16": 2, "DECOUPLED_LM": 40}
    for _ in range(400):
        nfaces = rng.randint(1, 12)
        lumps = []
        for name in rng.sample(names, rng.randint(1, len(names))):
            per = each[name] * (rng.randint(1, 6) if name.startswith("LMSTYLE") else 1)
            n = nfaces * per + rng.choice([0, 0, 0, -1, 1, -each[name]])
            lumps.append((name, bytes(rng.randrange(256) for _ in range(max(0, n)))))
        cases.append((lumps, nfaces))
    return cases


def check_lumps(cc, td, texts):
    d = Path(td) / "lumps"
    d.mkdir(exist_ok=True)
    (d / "bspx.c").write_text(texts[BSPXC])
    (d / "bspx.h").write_text(texts[BSPXH])
    (d / "drv.c").write_text(LUMP_DRIVER)
    exe = d / "drv"
    run([cc, "-std=gnu11", "-O1", "-g", "-w"] + SAN +
        ["-I", str(d), "-o", str(exe), str(d / "drv.c"), str(d / "bspx.c")], "does not build: bspx.c")
    cases = lump_cases()
    blob = bytearray(struct.pack("<I", len(cases)))
    for lumps, numfaces in cases:
        data = lump_file(lumps)
        blob += struct.pack("<II", numfaces, len(data)) + data
    (d / "cases.bin").write_bytes(bytes(blob))
    got = parse_lump_output(run([str(exe), str(d / "cases.bin")], "bspx lightmap lumps", ASAN_ENV), cases)
    for i, ((lumps, numfaces), g) in enumerate(zip(cases, got)):
        want = oracle(lumps, numfaces)
        if g != want:
            raise Fail("lumps: case %d (%s, %d faces):\n  got  %s\n  want %s"
                       % (i, [(n, len(p)) for n, p in lumps], numfaces, g, want))


# ---------------------------------------------------------------------------
# loader: gl_model.c's face lighting, lifted out

LOADER_SHIM = r"""
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bspx.h"
typedef unsigned char byte;
typedef int qboolean;
typedef float vec3_t[3];
#define true 1
#define false 0
#define MAXLIGHTMAPS 4
#define MAX_SURFACE_LIGHTMAP 255
#define TEX_SPECIAL 1
#define __thisfunc__ __func__
#define DotProduct(a,b) ((a)[0]*(b)[0]+(a)[1]*(b)[1]+(a)[2]*(b)[2])
@MSURFLM@
typedef struct { vec3_t position; } mvertex_t;
typedef struct { unsigned int v[2]; } medge_t;
typedef struct { float vecs[2][4]; int flags; } mtexinfo_t;
typedef struct msurface_s {
	int firstedge, numedges;
	mtexinfo_t *texinfo;
	int texturemins[2], extents[2];
	const msurflm_t *lm;
	byte styles[MAXLIGHTMAPS];
	byte *samples;
} msurface_t;
typedef struct {
	char name[64];
	byte *lightdata;
	int numsurfedges, *surfedges, numedges, numvertexes;
	medge_t *edges;
	mvertex_t *vertexes;
} qmodel_t;
static qmodel_t	model, *loadmodel = &model;
static bspx_t	mod_bspx;
static long	mod_lightsamples;
static char	printed[4096];
static jmp_buf	sys_error;
static int	in_load;
static void Con_Printf (const char *fmt, ...)
{
	va_list	a;
	va_start (a, fmt);
	vsnprintf (printed + strlen (printed), sizeof(printed) - strlen (printed), fmt, a);
	va_end (a);
}
#define Con_DPrintf(...) ((void)0)
static void Sys_Error (const char *fmt, ...)
{
	(void) fmt;
	if (in_load)
		longjmp (sys_error, 1);
	abort ();
}
static void *Hunk_AllocName (long size, const char *name) { (void) name; return calloc (1, size); }
"""

LOADER_DRIVER = r"""
static int	fails;
#define CHECK(c, ...) do { if (!(c)) { printf ("FAIL %d: ", __LINE__); printf (__VA_ARGS__); printf ("\n"); fails++; } } while (0)

/* a BSPX directory in memory: names, payloads */
static unsigned char	file[1 << 16];
static void Lumps (int n, const char **names, const void **data, const long *lens)
{
	unsigned char	*p = file + 8 + 32 * n;
	int		i;

	memset (file, 0, sizeof(file));
	for (i = 0; i < n; i++)
	{
		unsigned char	*e = file + 8 + 32 * i;
		unsigned int	o = (unsigned int)(p - file), l = (unsigned int) lens[i];
		strncpy ((char *) e, names[i], 24);
		memcpy (e + 24, &o, 4);
		memcpy (e + 28, &l, 4);
		memcpy (p, data[i], lens[i]);
		p += lens[i];
	}
	mod_bspx.base = file;
	mod_bspx.filesize = (long)(p - file);
	mod_bspx.dir = n ? file + 8 : NULL;
	mod_bspx.numlumps = n;
}

/* faces[k] is the rectangle x in [x0, x0 + w], y in [0, h] on the floor,
 * texture axes the world's */
static mvertex_t	verts[64];
static medge_t		edges[64];
static int		surfedges[64];
static mtexinfo_t	tex = {{{1, 0, 0, 0}, {0, 1, 0, 0}}, 0};
static msurface_t	surfs[16];
static byte		light[30000];
static void Rect (int k, float x0, float w, float h)
{
	int	i, v = 4 * k;
	verts[v + 0].position[0] = x0;     verts[v + 0].position[1] = 0;
	verts[v + 1].position[0] = x0 + w; verts[v + 1].position[1] = 0;
	verts[v + 2].position[0] = x0 + w; verts[v + 2].position[1] = h;
	verts[v + 3].position[0] = x0;     verts[v + 3].position[1] = h;
	for (i = 0; i < 4; i++)
	{
		edges[1 + v + i].v[0] = v + i;
		edges[1 + v + i].v[1] = v + (i + 1) % 4;
		surfedges[v + i] = 1 + v + i;
	}
	memset (&surfs[k], 0, sizeof(surfs[k]));
	surfs[k].firstedge = v;
	surfs[k].numedges = 4;
	surfs[k].texinfo = &tex;
}

static void World (void)
{
	model.lightdata = light;
	model.numsurfedges = 64;
	model.surfedges = surfedges;
	model.numedges = 64;
	model.edges = edges;
	model.numvertexes = 64;
	model.vertexes = verts;
	strcpy (model.name, "maps/t.bsp");
	mod_lightsamples = 10000;
	printed[0] = 0;
}

static const byte	own[4] = {0, 255, 255, 255};
static const byte	twostyles[4] = {0, 1, 255, 255};

/* load face k as the loaders do; false when it was a Sys_Error */
static int Face (int k, int lightofs, const byte *styles)
{
	in_load = 1;
	if (setjmp (sys_error))
	{
		in_load = 0;
		return 0;
	}
	Mod_FaceLighting (&surfs[k], k, styles, lightofs);
	in_load = 0;
	return 1;
}

static int Setup (int n)
{
	in_load = 1;
	if (setjmp (sys_error))
	{
		in_load = 0;
		return 0;
	}
	Mod_SetupBSPXLightmaps (n);
	in_load = 0;
	return 1;
}

static void Dec (unsigned char *row, int w, int h, unsigned int ofs, const float *v)
{
	row[0] = w & 255; row[1] = w >> 8; row[2] = h & 255; row[3] = h >> 8;
	memcpy (row + 4, &ofs, 4);
	memcpy (row + 8, v, 32);
}

int main (void)
{
	const char	*n_shift[] = {"LMSHIFT", "LMOFFSET", "LMSTYLE"};
	byte		shifts[8] = {3, 4, 9, 0};
	int		offsets[4] = {100, 200, 300, 400};
	byte		styles[16] = {5, 255, 255, 255,  6, 7, 255, 255,  1, 255, 255, 255,  2, 255, 255, 255};
	const void	*d_shift[] = {shifts, offsets, styles};
#define DEC2(w, h, ofs, v) (Dec (dec + 80, w, h, ofs, v), Lumps (1, n_dec, d_dec, l_dec), Setup (4))
	long		l_shift[] = {4, 16, 16};
	msurface_t	*s = surfs;

	World ();

	/* no lumps: as before */
	memset (&mod_bspx, 0, sizeof(mod_bspx));
	CHECK (Setup (4), "setup with no lumps");
	Rect (0, 0, 100, 40);
	CHECK (Face (0, 50, twostyles), "a plain face loads");
	CHECK (s[0].texturemins[0] == 0 && s[0].extents[0] == 112 && s[0].extents[1] == 48,
	       "plain extents %d %d", s[0].extents[0], s[0].extents[1]);
	CHECK (!s[0].lm && s[0].samples == light + 150 && s[0].styles[1] == 1, "plain face's own lightmap");
	Rect (1, -10, 4100, 16);	/* (4112 >> 4) + 1 = 258 luxels */
	CHECK (!Face (1, 0, own), "an oversize plain face is a Sys_Error");
	Rect (2, 0, 100, 40);
	CHECK (Face (2, 9990, own), "load") ;
	CHECK (!s[2].samples, "a plain lightmap past the samples is refused");

	/* LMSHIFT: faces 0..3 shift 3, 4, 9, 0 */
	Lumps (3, n_shift, d_shift, l_shift);
	CHECK (Setup (4) && !printed[0], "setup: %s", printed);
	Rect (0, 0, 100, 40);
	CHECK (Face (0, 50, twostyles), "shift 3 loads");
	CHECK (s[0].lm && s[0].lm->shift == 3 && !s[0].lm->decoupled, "shift 3 has its geometry");
	CHECK (s[0].texturemins[0] == 0 && s[0].extents[0] == 104 && s[0].extents[1] == 40,
	       "shift 3 extents %d %d", s[0].extents[0], s[0].extents[1]);
	CHECK (s[0].lm->size[0] == 14 && s[0].lm->size[1] == 6, "shift 3 size %d %d", s[0].lm->size[0], s[0].lm->size[1]);
	CHECK (s[0].samples == light + 300, "shift 3 takes LMOFFSET");
	CHECK (s[0].styles[0] == 5 && s[0].styles[1] == 255, "shift 3 takes LMSTYLE");
	Rect (1, 0, 100, 40);
	CHECK (Face (1, 50, own) && !s[1].lm && s[1].extents[0] == 112, "shift 4 needs no geometry");
	CHECK (s[1].samples == light + 600 && s[1].styles[1] == 7, "shift 4 takes LMOFFSET and LMSTYLE");
	Rect (2, 0, 100, 40);
	CHECK (Face (2, 50, twostyles), "shift 9 loads");
	CHECK (!s[2].lm && s[2].extents[0] == 112 && s[2].samples == light + 150 && s[2].styles[1] == 1,
	       "shift 9 falls back to the face's own lightmap and styles");
	Rect (3, 0, 300, 16);	/* 301 luxels at shift 0 */
	CHECK (Face (3, 60, own), "shift 0 too wide loads");
	CHECK (!s[3].lm && s[3].extents[0] == 304 && s[3].samples == light + 180,
	       "a face too wide at its shift falls back whole");

	/* too wide at 16 units, not at 32 */
	shifts[0] = 5;
	Lumps (3, n_shift, d_shift, l_shift);
	CHECK (Setup (4), "setup");
	Rect (0, -10, 4100, 16);
	CHECK (Face (0, 0, own), "a face too wide only at 16 units loads at 32");
	CHECK (s[0].lm && s[0].lm->size[0] == 130 && s[0].texturemins[0] == -32, "its size %d", s[0].lm ? s[0].lm->size[0] : -1);
	/* samples past the end, with the face's styles counted */
	shifts[0] = 3;
	offsets[0] = 10000 - 14 * 6 + 1;
	Lumps (3, n_shift, d_shift, l_shift);
	CHECK (Setup (4), "setup");
	Rect (0, 0, 100, 40);
	CHECK (Face (0, 0, own) && s[0].lm && !s[0].samples, "a scaled lightmap one sample past the end gets none");
	offsets[0] = 10000 - 14 * 6;
	Lumps (3, n_shift, d_shift, l_shift);
	CHECK (Setup (4) && Face (0, 0, own) && s[0].samples == light + 3 * offsets[0], "one that ends at the end is kept");
	styles[1] = 8;
	Lumps (3, n_shift, d_shift, l_shift);
	CHECK (Setup (4) && Face (0, 0, own) && !s[0].samples, "two styles at the end are two lightmaps");
	styles[1] = 255;

	/* a wrong LMSHIFT drops all three */
	l_shift[0] = 5;
	Lumps (3, n_shift, d_shift, l_shift);
	CHECK (Setup (4) && strstr (printed, "LMSHIFT is the wrong size"), "a bad LMSHIFT is reported: %s", printed);
	Rect (0, 0, 100, 40);
	CHECK (Face (0, 50, twostyles) && !s[0].lm && s[0].samples == light + 150 && s[0].styles[1] == 1,
	       "and every face is its own");
	l_shift[0] = 4;
	printed[0] = 0;

	/* DECOUPLED_LM */
	{
		const char	*n_dec[] = {"DECOUPLED_LM", "LMSHIFT", "LMSTYLE"};
		unsigned char	dec[8 * 40];
		const void	*d_dec[] = {dec, shifts, styles};
		long		l_dec[] = {4 * 40, 4, 16};
		const float	good[8] = {0.25f, 0, 0, 2, 0, 0, 0.5f, -1};	/* axes x/4 and z/2 */
		const float	zero[8] = {0, 0, 0, 1, 0, 1, 0, 0};
		float		nan8[8] = {0.25f, 0, 0, 2, 0, 0.5f, 0, 0};

		Dec (dec, 10, 5, 70, good);
		Dec (dec + 40, 0, 0, 0xffffffffu, zero);
		DEC2 (255, 255, 90, good);
		Dec (dec + 120, 3, 3, 80, good);
		Lumps (1, n_dec, d_dec, l_dec);
		CHECK (Setup (4), "setup");
		Rect (0, -10, 5000, 40);	/* oversize at 16: a decoupled face's extents are a bound only */
		CHECK (Face (0, 50, twostyles), "a decoupled face loads whatever its texture extents");
		CHECK (s[0].lm && s[0].lm->decoupled && s[0].lm->size[0] == 10 && s[0].lm->size[1] == 5,
		       "decoupled geometry");
		CHECK (s[0].lm->vecs[0][0] == 0.25f && s[0].lm->vecs[0][3] == 2 && s[0].lm->vecs[1][3] == -1,
		       "vecs as written, no half-luxel folded in");
		CHECK (fabsf (s[0].lm->unitsper[0] - 4) < 1e-6f && fabsf (s[0].lm->unitsper[1] - 2) < 1e-6f,
		       "world units a luxel %g %g", s[0].lm->unitsper[0], s[0].lm->unitsper[1]);
		CHECK (s[0].samples == light + 210 && s[0].styles[1] == 1, "its own offset and the face's styles");
		CHECK (s[0].extents[0] == 5008, "texture extents still measured: %d", s[0].extents[0]);
		Rect (1, 0, 100, 40);
		Rect (1, -10, 5000, 40);	/* too wide for 16 units: nothing may size a lightmap from that */
		CHECK (Face (1, 50, own) && s[1].lm && s[1].lm->size[0] == 1 && s[1].lm->size[1] == 1 && !s[1].samples,
		       "0xffffffff: no samples, one luxel, not a fallback");
		Rect (2, 0, 100, 40);
		CHECK (Face (2, 50, own) && s[2].lm && s[2].lm->size[0] == 255, "255 luxels is allowed");
		DEC2 (256, 1, 90, good);
		CHECK (Face (2, 50, own) && !s[2].lm && s[2].samples == light + 150, "256 luxels falls back");
		DEC2 (1, 0, 90, good);
		CHECK (Face (2, 50, own) && !s[2].lm && s[2].samples == light + 150, "0 luxels falls back");
		DEC2 (4, 4, 90, zero);
		CHECK (Face (2, 50, own) && !s[2].lm, "a zero axis falls back");
		nan8[3] = NAN;
		DEC2 (4, 4, 90, nan8);
		CHECK (Face (2, 50, own) && !s[2].lm, "a NaN offset falls back");
		nan8[3] = 0; nan8[5] = NAN;
		DEC2 (4, 4, 90, nan8);
		CHECK (Face (2, 50, own) && !s[2].lm, "a NaN axis falls back");
		nan8[5] = 1e7f;
		DEC2 (4, 4, 90, nan8);
		CHECK (Face (2, 50, own) && !s[2].lm, "an absurd axis falls back");
		nan8[5] = 0.5f; nan8[3] = INFINITY;
		DEC2 (4, 4, 90, nan8);
		CHECK (Face (2, 50, own) && !s[2].lm, "an infinite offset falls back");
		Rect (3, 0, 100, 40);
		CHECK (Face (3, 50, own) && s[3].lm && s[3].lm->size[0] == 3 && s[3].samples == light + 240,
		       "a 3x3 decoupled lightmap");
		Dec (dec + 120, 3, 3, 10000 - 8, good);
		Lumps (1, n_dec, d_dec, l_dec);
		Setup (4);
		CHECK (Face (3, 50, own) && s[3].lm && !s[3].samples, "a decoupled lightmap past the end gets none");
		Dec (dec + 120, 3, 3, 10000 - 9, good);
		Lumps (1, n_dec, d_dec, l_dec);
		Setup (4);
		CHECK (Face (3, 50, own) && s[3].samples, "one that ends at the end is kept");

		/* beside LMSHIFT, DECOUPLED_LM wins, and LMSTYLE applies to it */
		Lumps (3, n_dec, d_dec, l_dec);
		CHECK (Setup (4), "setup");
		Rect (0, 0, 100, 40);
		CHECK (Face (0, 50, twostyles) && s[0].lm && s[0].lm->decoupled && s[0].styles[0] == 5 && s[0].styles[1] == 255,
		       "decoupled over LMSHIFT, with LMSTYLE");
		l_dec[0] = 4 * 40 + 1;
		Lumps (1, n_dec, d_dec, l_dec);
		CHECK (Setup (4) && strstr (printed, "DECOUPLED_LM is the wrong size"), "a bad DECOUPLED_LM is reported");
		CHECK (Face (0, 50, own) && !s[0].lm && s[0].samples == light + 150, "and ignored");
	}

	if (!fails)
		printf ("ok\n");
	return fails != 0;
}
"""


def msurflm(texts):
    """gl_model.h's msurflm_t and the two macros, as written."""
    h = texts[GLMODH]
    i = h.index("typedef struct msurflm_s")
    j = h.index("typedef struct msurface_s")
    return h[i:j]


def check_loader(cc, td, texts):
    d = Path(td) / "loader"
    d.mkdir(exist_ok=True)
    g = texts[GLMOD]
    decl = g[g.index("static bspx_lmlumps_t\tmod_lmlumps;"):]
    decl = decl[:decl.index("\n", decl.index("#define BSPX_MAXSHIFT"))]
    parts = [block(g, "static qboolean CalcSurfaceExtents (", GLMOD),
             block(g, "static byte *Mod_FaceSamples (", GLMOD),
             decl,
             block(g, "static void Mod_SetupBSPXLightmaps (", GLMOD),
             block(g, "static qboolean Mod_DecoupledGeometry (", GLMOD),
             block(g, "static void Mod_FaceLighting (", GLMOD)]
    (d / "bspx.c").write_text(texts[BSPXC])
    (d / "bspx.h").write_text(texts[BSPXH])
    (d / "t.c").write_text(LOADER_SHIM.replace("@MSURFLM@", msurflm(texts)) + "\n".join(parts) + LOADER_DRIVER)
    exe = d / "t"
    run([cc, "-std=gnu11", "-O1", "-g", "-w"] + SAN + ["-I", str(d), "-o", str(exe), str(d / "t.c"),
                                                        str(d / "bspx.c"), "-lm"], "does not build: gl_model.c pieces")
    out = run([str(exe)], "gl_model.c face lighting", ASAN_ENV)
    expect("ok" in out, "gl_model.c face lighting:\n" + out)


# ---------------------------------------------------------------------------
# render: gl_rsurf.c's lightmap UVs and dynamic light, lifted out

RENDER_SHIM = r"""
#include <math.h>
#ifdef __SSE2__
#include <emmintrin.h>
static struct { int integer; } r_simd;
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char byte;
typedef int qboolean;
typedef float vec3_t[3];
#define true 1
#define false 0
#define DotProduct(a,b) ((a)[0]*(b)[0]+(a)[1]*(b)[1]+(a)[2]*(b)[2])
#define SURF_PLANEBACK 2
#define SURF_DRAWTURB 0x10
#define SURF_UNDERWATER 0x80
#define MAX_DLIGHTS 128
#define DLIGHTBITS_WORDS ((MAX_DLIGHTS + 31) / 32)
#define DLIGHT_PLANE_EPSILON 2.0f
#define DLIGHTBIT_TEST(b,i) ((b)[(i) >> 5] & (1u << ((i) & 31)))
@BLOCK@
#define LM_ATLAS_COLS 8
@MSURFLM@
typedef struct { vec3_t normal; float dist; } mplane_t;
typedef struct { int texeff_class; } texture_t;
typedef struct { float vecs[2][4]; texture_t *texture; int flags; } mtexinfo_t;
typedef struct msurface_s {
	mplane_t *plane;
	int flags;
	mtexinfo_t *texinfo;
	int texturemins[2], extents[2];
	const msurflm_t *lm;
	int light_s, light_t;
	unsigned int lightmaptexturenum;
	unsigned int dlightbits[4];
} msurface_t;
typedef struct { vec3_t origin; float radius, minlight; vec3_t color; qboolean dark; } dlight_t;
static dlight_t	cl_dlights[MAX_DLIGHTS];
static struct { int integer; } r_dlight_occlusion;
static int	lm_atlas_enabled, lm_atlas_rows = 1;
static unsigned int	blocklightscolor[BLOCK_WIDTH * BLOCK_HEIGHT * 3];
static int TextEff_DetailMaterial (int c) { return c; }
static qboolean R_DlightSurfaceOrigin (const msurface_t *s, int lnum, const vec3_t w, vec3_t l)
{
	(void) s; (void) lnum;
	l[0] = w[0]; l[1] = w[1]; l[2] = w[2];
	return true;
}
"""

RENDER_DRIVER = r"""
static int	fails;
#define CHECK(c, ...) do { if (!(c)) { printf ("FAIL %d: ", __LINE__); printf (__VA_ARGS__); printf ("\n"); fails++; } } while (0)

/* LM_SurfaceLightmapUV and R_AddDynamicLights' luxel loop as they read
 * before #1304 L4: the oracles for a vanilla face */
static void OldUV (const msurface_t *fa, const float *vec, float *s_out, float *t_out)
{
	float	s, t;
	s = DotProduct (vec, fa->texinfo->vecs[0]) + fa->texinfo->vecs[0][3];
	s -= fa->texturemins[0];
	s += fa->light_s*16;
	s += 8;
	s /= BLOCK_WIDTH*16;
	t = DotProduct (vec, fa->texinfo->vecs[1]) + fa->texinfo->vecs[1][3];
	t -= fa->texturemins[1];
	t += fa->light_t*16;
	t += 8;
	t /= BLOCK_HEIGHT*16;
	*s_out = s;
	*t_out = t;
}

static void OldDlights (msurface_t *surf, unsigned int *bl)
{
	int	smax = (surf->extents[0] >> 4) + 1, tmax = (surf->extents[1] >> 4) + 1;
	int	lnum, s, t, sd, td, i;
	float	dist, rad, minlight, brightness;
	vec3_t	impact, local;
	for (lnum = 0; lnum < MAX_DLIGHTS; lnum++)
	{
		unsigned int	*b = bl;
		if (!DLIGHTBIT_TEST (surf->dlightbits, lnum))
			continue;
		rad = cl_dlights[lnum].radius;
		dist = DotProduct (cl_dlights[lnum].origin, surf->plane->normal) - surf->plane->dist;
		rad -= fabs(dist);
		minlight = cl_dlights[lnum].minlight;
		if (rad < minlight)
			continue;
		minlight = rad - minlight;
		for (i = 0; i < 3; i++)
			impact[i] = cl_dlights[lnum].origin[i] - surf->plane->normal[i]*dist;
		local[0] = DotProduct (impact, surf->texinfo->vecs[0]) + surf->texinfo->vecs[0][3];
		local[1] = DotProduct (impact, surf->texinfo->vecs[1]) + surf->texinfo->vecs[1][3];
		local[0] -= surf->texturemins[0];
		local[1] -= surf->texturemins[1];
		for (t = 0; t < tmax; t++)
		{
			td = local[1] - t*16;
			if (td < 0) td = -td;
			for (s = 0; s < smax; s++)
			{
				sd = local[0] - s*16;
				if (sd < 0) sd = -sd;
				if (sd > td) dist = sd + (td>>1);
				else dist = td + (sd>>1);
				if (dist < minlight)
				{
					brightness = rad - dist;
					b[0] += (int)(brightness * cl_dlights[lnum].color[0] * 256.0f);
					b[1] += (int)(brightness * cl_dlights[lnum].color[1] * 256.0f);
					b[2] += (int)(brightness * cl_dlights[lnum].color[2] * 256.0f);
				}
				b += 3;
			}
		}
	}
}

static mplane_t		floorplane = {{0, 0, 1}, 0};
static texture_t	tx = {1};
static mtexinfo_t	tex = {{{1, 0, 0, 0}, {0, 1, 0, 0}}, &tx, 0};
static mtexinfo_t	skew = {{{0.75f, 0.5f, 0, 3.25f}, {-0.5f, 1.25f, 0, -7.5f}}, &tx, 0};

/* the floor face over x in [0, 96], y in [0, 48], texturemins (0, 0) */
static void Surf (msurface_t *s, const msurflm_t *lm, mtexinfo_t *ti)
{
	memset (s, 0, sizeof(*s));
	s->plane = &floorplane;
	s->texinfo = ti;
	s->extents[0] = 96;
	s->extents[1] = 48;
	s->lm = lm;
	s->light_s = 17;
	s->light_t = 33;
}

static unsigned int	ref[BLOCK_WIDTH * BLOCK_HEIGHT * 3];

static void Lights (msurface_t *s, unsigned int *out)
{
	int	n = SURF_LMWIDTH (s) * SURF_LMHEIGHT (s) * 3;
#ifdef __SSE2__
	r_simd.integer = 0;
	memset (blocklightscolor, 0, sizeof(blocklightscolor));
	R_AddDynamicLights (s);
	memcpy (out, blocklightscolor, n * sizeof(unsigned int));
	r_simd.integer = 1;
#endif
	memset (blocklightscolor, 0, sizeof(blocklightscolor));
	R_AddDynamicLights (s);
#ifdef __SSE2__
	CHECK (!memcmp (out, blocklightscolor, n * sizeof(unsigned int)), "SIMD and scalar luxels differ");
#endif
	memcpy (out, blocklightscolor, n * sizeof(unsigned int));
}

static int Same (const unsigned int *a, const unsigned int *b, int n)
{
	return !memcmp (a, b, n * sizeof(unsigned int));
}

int main (void)
{
	msurface_t	v, s4, d16, s3, d8, sk, skd;
	msurflm_t	lm4 = {{7, 4}, 4, false, {{0}}, {0}}, lm3 = {{13, 7}, 3, false, {{0}}, {0}};
	msurflm_t	ld16, ld8, lskd;
	unsigned int	a[BLOCK_WIDTH * 3 * 16], b[BLOCK_WIDTH * 3 * 16];
	int		i, k;

	memset (&ld16, 0, sizeof(ld16));
	ld16.decoupled = true;
	ld16.size[0] = 7; ld16.size[1] = 4;
	ld16.vecs[0][0] = ld16.vecs[1][1] = 1 / 16.0f;
	ld16.unitsper[0] = ld16.unitsper[1] = 16;
	ld8 = ld16;
	ld8.size[0] = 13; ld8.size[1] = 7;
	ld8.vecs[0][0] = ld8.vecs[1][1] = 1 / 8.0f;
	ld8.unitsper[0] = ld8.unitsper[1] = 8;

	Surf (&v, NULL, &tex);
	Surf (&s4, &lm4, &tex);
	Surf (&d16, &ld16, &tex);
	Surf (&s3, &lm3, &tex);
	Surf (&d8, &ld8, &tex);
	CHECK (SURF_LMWIDTH (&v) == 7 && SURF_LMHEIGHT (&v) == 4, "vanilla luxel count");
	CHECK (SURF_LMWIDTH (&s3) == 13 && SURF_LMHEIGHT (&d8) == 7, "BSPX luxel count from lm");

	/* UVs at a spread of points on the face */
	for (k = 0; k < 400; k++)
	{
		const float	p[3] = {(k * 37 % 97) * 0.99f, (k * 53 % 49) * 0.98f, 0};
		float	os, ot, s, t, s2, t2;

		OldUV (&v, p, &os, &ot);
		LM_SurfaceLightmapUV (&v, p, &s, &t);
		CHECK (s == os && t == ot, "a vanilla face's UV moved at %g %g: %.9g %.9g, was %.9g %.9g", p[0], p[1], s, t, os, ot);
		LM_SurfaceLightmapUV (&s4, p, &s2, &t2);
		CHECK (s2 == os && t2 == ot, "an LMSHIFT 4 face's UV is not vanilla's");
		LM_SurfaceLightmapUV (&d16, p, &s2, &t2);
		CHECK (fabsf (s2 - os) < 1e-6f && fabsf (t2 - ot) < 1e-6f,
		       "a DECOUPLED_LM face describing vanilla: %.9g %.9g, vanilla %.9g %.9g", s2, t2, os, ot);
		LM_SurfaceLightmapUV (&s3, p, &s, &t);
		LM_SurfaceLightmapUV (&d8, p, &s2, &t2);
		CHECK (fabsf (s2 - s) < 1e-6f && fabsf (t2 - t) < 1e-6f, "LMSHIFT 3 and DECOUPLED_LM at 8 disagree");
	}
	for (i = 0; i < 13; i++)
	{	/* luxel i's centre is on texel column light_s + i */
		const float	p[3] = {8.0f * i, 8.0f * (i % 7), 0};
		float	s, t;
		LM_SurfaceLightmapUV (&s3, p, &s, &t);
		CHECK (fabsf (s - (17 + i + 0.5f) / BLOCK_WIDTH) < 1e-6f && fabsf (t - (33 + i % 7 + 0.5f) / BLOCK_HEIGHT) < 1e-6f,
		       "LMSHIFT 3 luxel %d at %.9g %.9g", i, s * BLOCK_WIDTH, t * BLOCK_HEIGHT);
		LM_SurfaceLightmapUV (&d8, p, &s, &t);
		CHECK (fabsf (s - (17 + i + 0.5f) / BLOCK_WIDTH) < 1e-6f && fabsf (t - (33 + i % 7 + 0.5f) / BLOCK_HEIGHT) < 1e-6f,
		       "DECOUPLED_LM luxel %d at %.9g %.9g", i, s * BLOCK_WIDTH, t * BLOCK_HEIGHT);
	}

	/* a skewed texture: the decoupled face carries the same axes, /16 */
	Surf (&sk, NULL, &skew);
	sk.texturemins[0] = -16; sk.texturemins[1] = -32;
	memset (&lskd, 0, sizeof(lskd));
	lskd.decoupled = true;
	lskd.size[0] = 7; lskd.size[1] = 4;
	for (i = 0; i < 2; i++)
	{
		for (k = 0; k < 3; k++)
			lskd.vecs[i][k] = skew.vecs[i][k] / 16;
		lskd.vecs[i][3] = (skew.vecs[i][3] - sk.texturemins[i]) / 16;
	}
	Surf (&skd, &lskd, &skew);
	for (k = 0; k < 100; k++)
	{
		const float	p[3] = {k * 0.7f, k * 0.3f + 2, 0};
		float	os, ot, s, t;
		LM_SurfaceLightmapUV (&sk, p, &os, &ot);
		LM_SurfaceLightmapUV (&skd, p, &s, &t);
		CHECK (fabsf (s - os) < 2e-6f && fabsf (t - ot) < 2e-6f, "skewed decoupled UV %.9g %.9g vs %.9g %.9g", s, t, os, ot);
	}

	/* dynamic light: three lights at whole-unit positions over the face */
	{
		static const float	at[3][3] = {{20, 12, 40}, {64, 40, 8}, {-30, 20, 60}};
		for (i = 0; i < 3; i++)
		{
			memcpy (cl_dlights[i].origin, at[i], sizeof(at[i]));
			cl_dlights[i].radius = 200 + 50 * i;
			cl_dlights[i].minlight = 4;
			cl_dlights[i].color[0] = 1; cl_dlights[i].color[1] = 0.5f; cl_dlights[i].color[2] = 0.25f;
		}
		v.dlightbits[0] = s4.dlightbits[0] = d16.dlightbits[0] = s3.dlightbits[0] = d8.dlightbits[0] = 7;

		memset (ref, 0, sizeof(ref));
		OldDlights (&v, ref);
		Lights (&v, a);
		CHECK (Same (a, ref, 7 * 4 * 3), "a vanilla face's dynamic light moved");
		Lights (&s4, b);
		CHECK (Same (a, b, 7 * 4 * 3), "an LMSHIFT 4 face's dynamic light is not vanilla's");
		Lights (&d16, b);
		CHECK (Same (a, b, 7 * 4 * 3), "a DECOUPLED_LM face describing vanilla is not lit as vanilla");
		Lights (&s3, a);
		Lights (&d8, b);
		CHECK (Same (a, b, 13 * 7 * 3), "LMSHIFT 3 and DECOUPLED_LM at 8 are lit differently");

		/* Cross a word boundary, skip a word and visit the last slot. */
		cl_dlights[31] = cl_dlights[0];
		cl_dlights[32] = cl_dlights[1];
		cl_dlights[127] = cl_dlights[2];
		v.dlightbits[0] = v.dlightbits[3] = 1u << 31;
		v.dlightbits[1] = 1;
		Lights (&v, a);
		CHECK (Same (a, ref, 7 * 4 * 3), "sparse light mask changed vanilla lighting");
		v.dlightbits[1] = v.dlightbits[3] = 0;

		/* one light straight over luxel (5, 3) of the 8-unit grid */
		v.dlightbits[0] = s3.dlightbits[0] = d8.dlightbits[0] = 1;
		cl_dlights[0].origin[0] = 40; cl_dlights[0].origin[1] = 24; cl_dlights[0].origin[2] = 30;
		Lights (&s3, a);
		{
			int	best = 0;
			for (i = 1; i < 13 * 7; i++)
				if (a[i * 3] > a[best * 3])
					best = i;
			CHECK (best == 3 * 13 + 5, "LMSHIFT 3: brightest luxel %d, want %d", best, 3 * 13 + 5);
			CHECK (a[best * 3] == (unsigned int)(int)((200 - 30) * 256.0f), "its light %u", a[best * 3]);
			CHECK (a[(3 * 13 + 6) * 3] < a[best * 3] && a[(3 * 13 + 6) * 3] > 0, "one luxel over is dimmer, 8 units away");
		}
		Lights (&d8, b);
		CHECK (Same (a, b, 13 * 7 * 3), "and the DECOUPLED_LM face agrees");

		/* Sweep both edges with a fractional cutoff. A column 16.75
		 * units away still contributes at a cutoff of 16.5. */
		d16.dlightbits[0] = 1;
		cl_dlights[0].radius = 50.5f;
		cl_dlights[0].origin[1] = 16;
		for (i = -3; i <= 9; i++)
		{
			cl_dlights[0].origin[0] = i * 16 + 0.75f;
			memset (ref, 0, sizeof(ref));
			OldDlights (&v, ref);
			Lights (&v, a);
			CHECK (Same (a, ref, 7 * 4 * 3), "fractional light cutoff at column %d", i);
			Lights (&d16, b);
			CHECK (Same (b, ref, 7 * 4 * 3), "decoupled light cutoff at column %d", i);
		}
	}

	if (!fails)
		printf ("ok\n");
	return fails != 0;
}
"""


def check_render(cc, td, texts):
    d = Path(td) / "render"
    d.mkdir(exist_ok=True)
    r = texts[RSURF]
    blk = "\n".join(m.group(0) for m in re.finditer(r"#define\s+BLOCK_(WIDTH|HEIGHT)\s+\d+", r))
    expect(blk.count("BLOCK_") == 2, "gl_rsurf.c: no BLOCK_WIDTH / BLOCK_HEIGHT")
    marks = "engine/h2shared/r_dlightmark.h"
    parts = [defn((ROOT / marks).read_text(), "static inline int R_FirstDlightBit (", marks),
             defn(r, "static void R_AddDynamicLights (", RSURF),
             defn(r, "static void LM_SurfaceLightmapUV (", RSURF)]
    shim = RENDER_SHIM.replace("@BLOCK@", blk).replace("@MSURFLM@", msurflm(texts))
    (d / "t.c").write_text(shim + "\n".join(parts) + RENDER_DRIVER)
    exe = d / "t"
    run([cc, "-std=gnu11", "-O1", "-g", "-w"] + SAN + ["-o", str(exe), str(d / "t.c"), "-lm"],
        "does not build: gl_rsurf.c pieces")
    out = run([str(exe)], "gl_rsurf.c lightmap UVs and dynamic light", ASAN_ENV)
    expect("ok" in out, "gl_rsurf.c lightmap UVs and dynamic light:\n" + out)


# ---------------------------------------------------------------------------
# probe: engine/tests/lightprobe_test.c, on a copy of the tree

def check_probe(cc, td, texts):
    d = Path(td) / "probe"
    if d.exists():
        shutil.rmtree(d)
    for sub in ("engine/h2shared", "engine/hexen2", "common"):
        shutil.copytree(ROOT / sub, d / sub)
    (d / "engine/tests").mkdir(parents=True)
    for rel in (GLMODH, RLIGHT, PROBEH, PROBET):
        (d / rel).write_text(texts[rel])
    exe = d / "lightprobe_test"
    for mode in ("GL_DLSYM", "USE_GLES"):
        run([cc, "-std=gnu11", "-DGLQUAKE", "-DSDLQUAKE", "-D" + mode,
             "-I", str(d / "engine/hexen2"), "-I", str(d / "engine/h2shared"), "-I", str(d / "common"),
             "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
             "-o", str(exe), str(d / PROBET), "-lm"], "does not build: lightprobe_test (%s)" % mode)
        run([str(exe)], "lightprobe_test (%s)" % mode)


# ---------------------------------------------------------------------------
# wiring

def check_pins(texts):
    for rel in (RSURF, RLIGHT, PROBEH):
        left = re.findall(r"extents\[[01]\]\s*>>\s*4", texts[rel])
        expect(not left, "%s: a luxel count is still (extents >> 4) + 1: use SURF_LMWIDTH / SURF_LMHEIGHT" % rel)
    g = texts[GLMOD]
    # by its closing line: its body holds a '{' character literal
    i = g.index("\nstatic void Mod_SetDrawingFlags(msurface_t *out)\n{")
    sd = g[i:g.index("\n}\n", i)]
    expect("out->texturemins[i] = -8192;\n\t\t\t}\n\t\t\tout->lm = NULL;" in sd,
           "gl_model.c: a tiled face must drop its BSPX geometry with its extents")
    expect(g.count("\t\tMod_FaceLighting (out, surfnum, in->styles, LittleLong(in->lightofs));") == 2,
           "gl_model.c: both face loaders must go through Mod_FaceLighting")
    expect(g.count("\tMod_SetupBSPXLightmaps (count);\n") == 2,
           "gl_model.c: both face loaders must find the lightmap lumps")
    bm = block(g, "static void Mod_LoadBrushModel (", GLMOD)
    tail = bm[bm.rindex("memset (&mod_bspx"):]
    expect("memset (&mod_lmlumps, 0, sizeof(mod_lmlumps));" in tail and "mod_facelms = NULL;" in tail,
           "gl_model.c: the lightmap lumps point into the load buffer and must be forgotten with it")
    u = texts[USAGE]
    expect("LMSHIFT" in u and "DECOUPLED_LM" in u, "USAGE.md: LMSHIFT / DECOUPLED_LM are not documented")
    expect("python3 tools/test_bspx_lightmaps.py" in texts[EXTENDED], "extended.yml does not run this test")


# ---------------------------------------------------------------------------

PARTS = [
    ("lumps", (BSPXC, BSPXH), check_lumps),
    ("loader", (BSPXC, BSPXH, GLMOD, GLMODH), check_loader),
    ("render", (RSURF, GLMODH), check_render),
    ("probe", (GLMODH, RLIGHT, PROBEH, PROBET), check_probe),
]


def run_all(cc, td, texts, base=None):
    """Runs every part whose inputs differ from base (all of them with no base)."""
    check_pins(texts)
    for name, files, fn in PARTS:
        if base is not None and all(texts[f] == base[f] for f in files):
            continue
        fn(cc, td, texts)


MUTANTS = [
    # bspx.c
    (BSPXC, "lumps: sizes in 32 bits", "	if (count <= 0 || (long long)size != count * each)",
     "	if (count <= 0 || size != (long)(int)(count * each))"),
    (BSPXC, "lumps: any size", "	if (count <= 0 || (long long)size != count * each)\n	{\n		*bad = 1;",
     "	if (count <= 0)\n	{\n		*bad = 1;"),
    (BSPXC, "lumps: styles any size", "	if (count <= 0 || size % (count * bytes) || size / (count * bytes) > 255)",
     "	if (count <= 0)"),
    (BSPXC, "lumps: bad shift keeps offsets", "		mask |= BSPX_BAD_LMSHIFT;\n		lm->offsets = NULL;\n", "		mask |= BSPX_BAD_LMSHIFT;\n"),
    (BSPXC, "lumps: bad shift keeps styles", "		lm->offsets = NULL;\n		lm->styles = NULL;\n", "		lm->offsets = NULL;\n"),
    (BSPXC, "lumps: LMSTYLE wins", "	lm->styles = BSPX_StylesLump (bx, \"LMSTYLE16\", numfaces, 2, &perface, &bad);",
     "	lm->styles = NULL; bad = 0;"),
    (BSPXC, "lumps: no fallback from a bad LMSTYLE16", "	else\n	{\n		lm->styles = BSPX_StylesLump (bx, \"LMSTYLE\"",
     "	else if (!(mask & BSPX_BAD_LMSTYLE))\n	{\n		lm->styles = BSPX_StylesLump (bx, \"LMSTYLE\""),
    (BSPXC, "face: LMSHIFT wins over decoupled", "	if (lm->decoupled)\n	{\n		const unsigned char	*d",
     "	if (lm->decoupled && !lm->shifts)\n	{\n		const unsigned char	*d"),
    (BSPXC, "face: 0xffffffff is an offset", "		out->lightofs = ofs == 0xffffffffu ? -1 : (long long)ofs;",
     "		out->lightofs = (long long)ofs;"),
    (BSPXC, "face: decoupled offset signed", "		out->lightofs = ofs == 0xffffffffu ? -1 : (long long)ofs;",
     "		out->lightofs = (int)ofs;"),
    (BSPXC, "face: vecs misread", "				out->vecs[i][j] = BSPX_ReadFloat (d + 8 + (i * 4 + j) * 4);",
     "				out->vecs[i][j] = BSPX_ReadFloat (d + 8 + (j * 2 + i) * 4);"),
    (BSPXC, "face: styles stride", "			(long long)face * lm->stylesperface * lm->stylebytes;",
     "			(long long)face * 4 * lm->stylebytes;"),
    (BSPXC, "face: styles past 255 kept", "			if (st >= 255)\n			{\n				st = 255;\n				ended = 1;\n			}",
     "			if (st == 255 || st == 0xffff)\n			{\n				st = 255;\n				ended = 1;\n			}"),
    (BSPXC, "face: styles go on past the end", "			if (!ended && i < lm->stylesperface)", "			if (i < lm->stylesperface)"),
    (BSPXC, "face: reads past the face's styles", "			if (!ended && i < lm->stylesperface)", "			if (!ended)"),
    # gl_model.c
    (GLMOD, "extents: vanilla grid always", "		bmins[i] = (int) floor(mins[i]/unit);", "		bmins[i] = (int) floor(mins[i]/16) * 16 / unit;"),
    (GLMOD, "extents: limit at 16 units", "(s->extents[i]>>shift)+1 > MAX_SURFACE_LIGHTMAP", "(s->extents[i]>>4)+1 > MAX_SURFACE_LIGHTMAP"),
    (GLMOD, "samples: vanilla size", "	size = (long long)SURF_LMWIDTH (s) * SURF_LMHEIGHT (s) * maps;",
     "	size = (long long)((s->extents[0] >> 4) + 1) * ((s->extents[1] >> 4) + 1) * maps;"),
    (GLMOD, "face: no shift range check", "	else if (f.shift >= 0 && f.shift <= BSPX_MAXSHIFT && lm && CalcSurfaceExtents (s, f.shift))",
     "	else if (lm && CalcSurfaceExtents (s, f.shift & 15))"),
    (GLMOD, "face: oversize shifted kept", "	else if (f.shift >= 0 && f.shift <= BSPX_MAXSHIFT && lm && CalcSurfaceExtents (s, f.shift))",
     "	else if (f.shift >= 0 && f.shift <= BSPX_MAXSHIFT && lm && (CalcSurfaceExtents (s, f.shift) || 1))"),
    (GLMOD, "face: size not from the shift", "		lm->size[0] = (s->extents[0] >> f.shift) + 1;", "		lm->size[0] = (s->extents[0] >> 4) + 1;"),
    (GLMOD, "face: fallback keeps the BSPX offset", "			Sys_Error (\"Bad surface extents\");\n		s->samples = Mod_FaceSamples (s, lightofs);\n		return;\n	}\n	if (f.hasstyles)",
     "			Sys_Error (\"Bad surface extents\");\n		s->samples = Mod_FaceSamples (s, f.lightofs);\n		return;\n	}\n	if (f.hasstyles)"),
    (GLMOD, "face: fallback keeps the BSPX styles", "	if (!ok)\n	{", "	if (!ok)\n	{\n		if (f.hasstyles)\n			memcpy (s->styles, f.styles, MAXLIGHTMAPS);"),
    (GLMOD, "face: styles ignored", "	if (f.hasstyles)\n		memcpy (s->styles, f.styles, MAXLIGHTMAPS);\n	s->samples", "	s->samples"),
    (GLMOD, "face: LMOFFSET ignored", "	s->samples = Mod_FaceSamples (s, f.lightofs);\n}", "	s->samples = Mod_FaceSamples (s, lightofs);\n}"),
    (GLMOD, "face: no-lightmap decoupled is a fallback", "		if (lm && f.lightofs == -1)\n", "		if (0)\n"),
    (GLMOD, "face: no-lightmap decoupled sized by its texture", "			lm->size[0] = lm->size[1] = 1;\n",
     "			lm->size[0] = (s->extents[0] >> 4) + 1; lm->size[1] = (s->extents[1] >> 4) + 1;\n"),
    (GLMOD, "face: decoupled oversize at 16 is a Sys_Error", "		 * the dlight marking asks of them; the lightmap is lm's */\n		CalcSurfaceExtents (s, 4);",
     "		 * the dlight marking asks of them; the lightmap is lm's */\n		if (!CalcSurfaceExtents (s, 4)) Sys_Error (\"x\");"),
    (GLMOD, "decoupled: 256 luxels", "		if (f->size[i] < 1 || f->size[i] > MAX_SURFACE_LIGHTMAP)", "		if (f->size[i] < 1 || f->size[i] > 256)"),
    (GLMOD, "decoupled: 0 luxels", "		if (f->size[i] < 1 || f->size[i] > MAX_SURFACE_LIGHTMAP)", "		if (f->size[i] > MAX_SURFACE_LIGHTMAP)"),
    (GLMOD, "decoupled: NaN passes", "		if (!(len > 1e-6 && len < 1e6 && fabs (f->vecs[i][3]) < 1e9))",
     "		if (len <= 1e-6 || len >= 1e6 || fabs (f->vecs[i][3]) >= 1e9)"),
    (GLMOD, "decoupled: units a luxel", "		lm->unitsper[i] = (float)(1.0 / len);", "		lm->unitsper[i] = (float)len;"),
    (GLMOD, "decoupled: half a luxel folded in (FTEQW's +0.5 twice)", "		memcpy (lm->vecs[i], f->vecs[i], sizeof(lm->vecs[i]));",
     "		memcpy (lm->vecs[i], f->vecs[i], sizeof(lm->vecs[i]));\n		lm->vecs[i][3] += 0.5f;"),
    (GLMOD, "setup: no report", "		Con_Printf (\"%s: BSPX DECOUPLED_LM is the wrong size; ignored\\n\", loadmodel->name);", ""),
    (GLMOD, "wiring: tiled face keeps lm", "				out->texturemins[i] = -8192;\n			}\n			out->lm = NULL;", "				out->texturemins[i] = -8192;\n			}"),
    (GLMOD, "wiring: lumps kept after the load", "	memset (&mod_lmlumps, 0, sizeof(mod_lmlumps));\n", ""),
    # gl_model.h
    (GLMODH, "macro: height from width", "((s)->lm ? (s)->lm->size[1] : ((s)->extents[1] >> 4) + 1)",
     "((s)->lm ? (s)->lm->size[0] : ((s)->extents[1] >> 4) + 1)"),
    (GLMODH, "macro: lm ignored", "#define SURF_LMWIDTH(s)\t\t((s)->lm ? (s)->lm->size[0] : ((s)->extents[0] >> 4) + 1)",
     "#define SURF_LMWIDTH(s)\t\t(((s)->extents[0] >> 4) + 1)"),
    # gl_rsurf.c
    (RSURF, "uv: shift path at 16", "		s += fa->light_s << shift;", "		s += fa->light_s * 16;"),
    (RSURF, "uv: shift half luxel", "		t += (1 << shift) * 0.5f;", "		t += 8;"),
    (RSURF, "uv: decoupled no half luxel", "		s += fa->light_s + 0.5f;", "		s += fa->light_s;"),
    (RSURF, "uv: decoupled scaled as texture", "		t /= BLOCK_HEIGHT;\n	}\n	else if (fa->lm)", "		t /= BLOCK_HEIGHT * 16;\n	}\n	else if (fa->lm)"),
    (RSURF, "uv: decoupled path off", "	if (fa->lm && fa->lm->decoupled)\n	{	/* BSPX DECOUPLED_LM", "	if (0)\n	{	/* BSPX DECOUPLED_LM"),
    (RSURF, "dlight: shift step 16", "		step[0] = step[1] = surf->lm ? (float)(1 << surf->lm->shift) : 16.0f;",
     "		step[0] = step[1] = 16.0f;"),
    (RSURF, "dlight: decoupled step in luxels", "		step[0] = surf->lm->unitsper[0];", "		step[0] = 1;"),
    (RSURF, "dlight: decoupled local in luxels",
     "			local[0] = (DotProduct (impact, surf->lm->vecs[0]) + surf->lm->vecs[0][3]) * step[0];",
     "			local[0] = (DotProduct (impact, surf->lm->vecs[0]) + surf->lm->vecs[0][3]);"),
    (RSURF, "dlight: vanilla step rounded", "			td = local[1] - t*step[1];", "			td = local[1] - (int)(t*step[1] + 0.5f) - 0.25f;"),
    # gl_rlight.c / gl_lightprobe.h
    (RLIGHT, "lightpoint: shift ignored", "				ds = (ds << 4) >> surf->lm->shift;\n", ""),
    (RLIGHT, "lightpoint: decoupled ignored", "			if (surf->lm && surf->lm->decoupled)\n			{\n				if (!R_DecoupledLuxel (surf, mid, &ds, &dt))",
     "			if (0)\n			{\n				if (!R_DecoupledLuxel (surf, mid, &ds, &dt))"),
    (RLIGHT, "interpolate: rows vanilla wide", "	int width = SURF_LMWIDTH (surf);", "	int width = (surf->extents[0] >> 4) + 1;"),
    (PROBEH, "probe: shift ignored", "				*dt = (*dt << 4) >> surf->lm->shift;\n", ""),
    (PROBEH, "probe: decoupled bound off by one", "u <= lm->size[0] - 1", "u <= lm->size[0]"),
    (PROBEH, "probe: NaN on the lightmap", "	if (!(u >= 0 && v >= 0 && u <= lm->size[0] - 1 && v <= lm->size[1] - 1))",
     "	if (u < 0 || v < 0 || u > lm->size[0] - 1 || v > lm->size[1] - 1)"),
    (PROBEH, "probe: decoupled ignored", "				return R_DecoupledLuxel (surf, mid, ds, dt) ? (int)index + 1 : -1;\n", ""),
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
            sys.exit("FAIL: BSPX lightmaps (#1304 L4):\n" + str(f))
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
    print("PASS BSPX lightmaps (#1304 L4): LMSHIFT, LMOFFSET, LMSTYLE(16) and DECOUPLED_LM are taken only at "
          "their exact sizes and never read past (ASan, 400 random lump sets against an oracle); faces measure "
          "at their own grid and fall back whole to their own lightmap when theirs cannot be used; vanilla UVs "
          "and dynamic light are unchanged, and LMSHIFT, DECOUPLED_LM and vanilla agree wherever they describe "
          "the same luxels, in the UVs, the dynamic light, the light probe and the light under a point; "
          "%d mutants caught" % (0 if quick else len(MUTANTS)))


if __name__ == "__main__":
    main()
