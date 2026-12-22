#!/usr/bin/env python3
"""The BSPX lump directory and RGBLIGHTING (#1304 L4).

engine/h2shared/bspx.c is compiled alone, under AddressSanitizer, with each
test BSP held in a heap block of exactly its own size, so any read past the
file is a crash, not a silent pass.  On it:

  plain     a BSP with no directory is BSPX_NONE; so is trailing data that is
            not "BSPX", and a "BSPX" with no room for its count
  found     lumps are found by name, at the offsets and sizes written, past a
            last standard lump of any length (the directory is 4-aligned)
  names     a name must match all of itself: "RGBLIGHTING" does not find
            "RGBLIGHTINGX" or "RGBLIGHT"; a 23-character name and a 24-byte
            unterminated one both work; the first of two lumps of one name wins
  empty     a lump of length 0 is not found; an empty standard lump whose
            offset is past the file does not move the directory
  bad       a count the file cannot hold, an entry past the file, and an offset
            near 4 GiB whose 32-bit sum with its length wraps (FTEQW's check
            passes that one) are each BSPX_BAD, and then nothing is found
  rgb       RGBLIGHTING is taken only at exactly three bytes per white sample,
            or any whole number of samples with no white lump; wrong sizes
            are -1; BSPX_RGBToMono takes the largest channel
  random    5000 seeded corruptions of a good file: setup never reads outside
            it, and every lump it returns lies inside it

tools/bspx_tool.py's writer round-trips through the C reader.

gl_model.c's Mod_FaceSamples, Mod_BlendColoredLight and Mod_LoadBSPXLighting
are lifted out as written and run against stubs:

  faces     a face lightmap is kept only while all of its styles' samples lie
            inside what was loaded; one sample over, a negative offset, an
            offset past the end are each refused; styles count to the first 255
  light     gl_coloredlight 1 copies RGBLIGHTING and marks the map lit;
            0 keeps the map's own white lump, and with none makes it from the
            RGB as the compiler would (the largest channel); 2 blends exactly
            as the .lit path did before it was lifted into a function; a wrong
            size is reported and falls through

and the wiring is pinned: a .lit beside the map wins over the lump (FTEQW's
order), the directory is found before the lighting is read and forgotten when
the load ends, the software and server loaders make white light from the lump
when the map has none, and every target compiles bspx.c.

Then every mutant in MUTANTS must fail one of them.

    python3 tools/test_bspx.py
"""
import os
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
import bspx_tool  # noqa: E402

BSPXC = "engine/h2shared/bspx.c"
BSPXH = "engine/h2shared/bspx.h"
GLMOD = "engine/h2shared/gl_model.c"
GLMODH = "engine/h2shared/gl_model.h"
SWMOD = "engine/h2shared/model.c"
SVMOD = "engine/h2shared/sv_model.c"
CMAKE = "engine/CMakeLists.txt"
USAGE = "USAGE.md"
FILES = (BSPXC, BSPXH, GLMOD, GLMODH, SWMOD, SVMOD, CMAKE, USAGE)


class Fail(Exception):
    pass


# the stubs' hunk never frees; a leak is not what this test is about
ASAN_ENV = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")


def read(rel):
    return (ROOT / rel).read_text()


def block(text, sig, where):
    """The definition of sig (a prototype, ending in ';', is skipped)."""
    i = text.find("\n" + sig)
    while i >= 0 and text[i:text.find("\n", i + 1)].rstrip().endswith(";"):
        i = text.find("\n" + sig, i + 1)
    if i < 0:
        raise Fail("%s: no `%s`" % (where, sig))
    o = text.index("{", i)
    depth = 0
    for k in range(o, len(text)):
        depth += text[k] == "{"
        depth -= text[k] == "}"
        if depth == 0:
            return text[i + 1:k + 1]
    raise Fail("unbalanced " + sig)


# ---------------------------------------------------------------------------
# bspx.c on its own

DRIVER = r"""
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

/* argv[1] holds cases: count, then per case monolen, the names (count, then
 * each NUL-terminated), the file size and the file.  Per case it prints the
 * status, then per name the lump's offset and size or "none", then the
 * RGBLIGHTING answer and its mono samples. */
int main (int argc, char **argv)
{
	FILE	*f = fopen (argv[1], "rb");
	unsigned	ncases = rd (f), c;

	(void) argc;
	for (c = 0; c < ncases; c++)
	{
		long	monolen = (long) rd (f), size, i, n;
		unsigned	nnames = rd (f), k;
		char	names[16][32];
		unsigned char	*buf;
		int	lumps[30];
		bspx_t	bx;
		bspx_status_t	st;
		const unsigned char	*rgb;

		for (k = 0; k < nnames; k++)
		{
			int	j = 0, ch;
			while ((ch = fgetc (f)) > 0)
				names[k][j++] = (char) ch;
			names[k][j] = 0;
		}
		size = (long) rd (f);
		buf = malloc (size ? size : 1);	/* exactly the file: ASan guards its end */
		if (size && fread (buf, 1, size, f) != (size_t) size)
			return 2;
		memset (lumps, 0, sizeof(lumps));
		if (size >= 124)
			memcpy (lumps, buf + 4, sizeof(lumps));
		st = BSPX_Setup (&bx, buf, size, lumps, 15);
		printf ("%s %d\n", st == BSPX_OK ? "ok" : st == BSPX_BAD ? "bad" : "none", bx.numlumps);
		for (k = 0; k < nnames; k++)
		{
			long	len;
			const unsigned char	*p = BSPX_FindLump (&bx, names[k], &len);

			if (!p)
				printf ("%s none %ld\n", names[k], len);
			else
			{
				long	ofs = (long)(p - buf);
				if (ofs < 0 || ofs > size || len > size - ofs)
					printf ("%s OUTSIDE\n", names[k]);
				else
				{	/* touch every byte, so ASan sees a lump that lies */
					unsigned	sum = 0;
					long	j;
					for (j = 0; j < len; j++)
						sum += p[j];
					printf ("%s %ld %ld %u\n", names[k], ofs, len, sum);
				}
			}
		}
		n = BSPX_RGBLighting (&bx, monolen, &rgb);
		printf ("rgb %ld %ld\n", n, rgb ? (long)(rgb - buf) : -1L);
		printf ("mono");
		if (n > 0)
		{
			unsigned char	*mono = malloc (n);
			BSPX_RGBToMono (rgb, mono, n);
			for (i = 0; i < n && i < 8; i++)
				printf (" %d", mono[i]);
			free (mono);
		}
		printf ("\n");
		free (buf);
	}
	return 0;
}
"""


def base_bsp(lightlen=12, tail_lump=5):
    """A BSP whose lumps are arbitrary bytes: only their extents matter here."""
    lumps = [b""] * 15
    lumps[0] = b"{\n}\n\0"
    lumps[8] = bytes(range(lightlen))
    lumps[13] = bytes(64)
    lumps[14] = b"x" * tail_lump    # the last lump in the file, of any length
    return bspx_tool.Bsp(29, lumps, [])


def raw_with_dir(entries, count=None, prefix=None):
    """A BSP then a hand-made BSPX directory: entries of (name bytes, ofs, len)
    with ofs relative to the end of the directory when it is an int, or a
    ("abs", n) pair for an absolute offset; payload bytes follow."""
    b = bytearray(prefix if prefix is not None else base_bsp().write())
    while len(b) % 4:
        b.append(0)
    d = len(b)
    n = len(entries) if count is None else count
    b += b"BSPX" + struct.pack("<I", n)
    dir_end = d + 8 + 32 * len(entries)
    payload = bytearray()
    rows = []
    for name, ofs, ln, data in entries:
        if isinstance(ofs, tuple):
            o = ofs[1]
        else:
            o = dir_end + len(payload)
            payload += data
        rows.append(name.ljust(24, b"\0")[:24] + struct.pack("<II", o & 0xFFFFFFFF, ln & 0xFFFFFFFF))
    for r in rows:
        b += r
    b += payload
    return bytes(b)


class Driver:
    """Runs cases in batches: one process, each file in its own exact heap block."""

    def __init__(self, exe, td):
        self.exe, self.td = exe, td

    def many(self, cases):
        """cases: (data, monolen, names) -> [(status, count, found, rgb, mono)]"""
        blob = bytearray(struct.pack("<I", len(cases)))
        for data, monolen, names in cases:
            blob += struct.pack("<II", monolen, len(names))
            for n in names:
                blob += n.encode() + b"\0"
            blob += struct.pack("<I", len(data)) + data
        p = Path(self.td) / "cases.bin"
        p.write_bytes(bytes(blob))
        r = subprocess.run([str(self.exe), str(p)], capture_output=True, text=True, env=ASAN_ENV)
        if r.returncode:
            raise Fail("bspx driver crashed (exit %d):\n%s" % (r.returncode, r.stderr[-1500:]))
        lines = r.stdout.split("\n")
        out, k = [], 0
        for data, monolen, names in cases:
            st, cnt = lines[k].split()
            k += 1
            found = {}
            for _ in names:
                f = lines[k].split()
                k += 1
                found[f[0]] = None if f[1] == "none" else ("OUTSIDE" if f[1] == "OUTSIDE" else
                                                           (int(f[1]), int(f[2])))
            rgb = lines[k].split()
            mono = [int(x) for x in lines[k + 1].split()[1:]]
            k += 2
            out.append((st, int(cnt), found, (int(rgb[1]), int(rgb[2])), mono))
        return out

    def one(self, data, monolen=0, names=()):
        return self.many([(data, monolen, list(names))])[0]


def expect(cond, what):
    if not cond:
        raise Fail(what)


def check_parser(drv):
    plain = base_bsp().write()
    st, n, found, rgb, _ = drv.one(plain, 12, ["RGBLIGHTING"])
    expect(st == "none" and n == 0 and found["RGBLIGHTING"] is None and rgb == (0, -1),
           "plain: a BSP with no directory is %s %d" % (st, n))
    st, *_ = drv.one(plain + b"JUNKJUNKJUNK", 12)
    expect(st == "none", "plain: trailing junk read as %s" % st)
    st, *_ = drv.one(plain + b"BSPX\1\0\0", 12)
    expect(st == "none", "plain: a BSPX id with no room for its count read as %s" % st)
    st, *_ = drv.one(plain[:100], 12)
    expect(st == "none", "plain: a file shorter than its header read as %s" % st)

    # found, at every length of the last standard lump (so every alignment)
    rgbdata = bytes((i * 37) & 255 for i in range(36))
    for tail in range(0, 8):
        bsp = base_bsp(tail_lump=tail)
        bsp.bspx = [("RGBLIGHTING", rgbdata), ("LMSHIFT", b"\4" * 7), ("LIGHTINGDIR", bytes(36))]
        data = bsp.write()
        st, n, found, rgb, mono = drv.one(data, 12, ["RGBLIGHTING", "LMSHIFT", "LIGHTINGDIR",
                                                                 "LMOFFSET"])
        expect(st == "ok" and n == 3, "found: tail %d: %s %d" % (tail, st, n))
        back = bspx_tool.Bsp.parse(data)
        for name in ("RGBLIGHTING", "LMSHIFT", "LIGHTINGDIR"):
            got = found[name]
            expect(got not in (None, "OUTSIDE") and data[got[0]:got[0] + got[1]] == back.find(name),
                   "found: tail %d: %s at %r is not the lump written" % (tail, name, got))
        expect(found["LMOFFSET"] is None, "found: a lump that is not there was found")
        expect(rgb == (12, found["RGBLIGHTING"][0]), "rgb: 12 samples not taken: %r" % (rgb,))
        want = [max(rgbdata[3 * i:3 * i + 3]) for i in range(8)]
        expect(mono == want, "rgb: mono %r, want the largest channel %r" % (mono, want))

    # names
    data = raw_with_dir([(b"RGBLIGHTINGX", 0, 3, b"abc"), (b"RGBLIGHT", 0, 3, b"def"),
                         (b"A" * 23, 0, 2, b"gh"), (b"B" * 24, 0, 2, b"ij"),
                         (b"DUP", 0, 1, b"1"), (b"DUP", 0, 2, b"22")])
    st, n, found, *_ = drv.one(data, 0, ["RGBLIGHTING", "A" * 23, "B" * 24, "DUP"])
    expect(st == "ok" and n == 6, "names: %s %d" % (st, n))
    expect(found["RGBLIGHTING"] is None, "names: RGBLIGHTING found a longer or shorter name")
    expect(found["A" * 23] is not None and found["A" * 23][1] == 2, "names: a 23-character name")
    expect(found["B" * 24] is not None and found["B" * 24][1] == 2, "names: a 24-byte unterminated name")
    expect(found["DUP"] is not None and found["DUP"][1] == 1, "names: the first lump of a name must win")

    # empty
    data = raw_with_dir([(b"EMPTY", 0, 0, b""), (b"RGBLIGHTING", 0, 6, b"abcdef")])
    st, n, found, rgb, _ = drv.one(data, 0, ["EMPTY"])
    expect(st == "ok" and found["EMPTY"] is None, "empty: a zero-length lump was found")
    expect(rgb[0] == 2, "rgb: two samples with no white lump, got %r" % (rgb,))
    pre = bytearray(base_bsp().write())
    struct.pack_into("<ii", pre, 4 + 8 * 4, 10 ** 8, 0)   # empty VISIBILITY far past the file
    data = raw_with_dir([(b"RGBLIGHTING", 0, 36, bytes(36))], prefix=bytes(pre))
    st, *_ = drv.one(data, 12)
    expect(st == "ok", "empty: an empty lump past the file moved the directory: %s" % st)

    # bad
    good = [(b"RGBLIGHTING", 0, 36, bytes(36))]
    # the length of every two-entry file below
    plen = len(raw_with_dir([(b"X", ("abs", 0), 0, b"")] + good))
    cases = {
        "a count the file cannot hold": raw_with_dir(good, count=1000),
        "a count one entry more than the file holds":
            raw_with_dir([(b"RGBLIGHTING", 0, 6, b"abcdef")], count=2),
        "a count near 2^32": raw_with_dir(good, count=0xFFFFFFFF),
        "a count of 2^27, whose 32-byte entries wrap 32 bits": raw_with_dir(good, count=1 << 27),
        "an entry past the file": raw_with_dir([(b"X", ("abs", plen - 4), 8, b"")] + good),
        "an entry that ends one byte past the file": raw_with_dir([(b"X", ("abs", plen - 7), 8, b"")] + good),
        "an offset past the file": raw_with_dir([(b"X", ("abs", plen + 1), 0, b"")] + good),
        "an offset whose sum with its length wraps 32 bits":
            raw_with_dir([(b"X", ("abs", 0xFFFFFF00), 0x200, b"")] + good),
        "a length near 2^32": raw_with_dir([(b"X", ("abs", 4), 0xFFFFFFFF, b"")] + good),
    }
    for what, data in cases.items():
        st, n, found, rgb, _ = drv.one(data, 12, ["RGBLIGHTING", "X"])
        expect(st == "bad" and n == 0 and found["RGBLIGHTING"] is None and rgb == (0, -1),
               "bad: %s read as %s %d, RGBLIGHTING %r" % (what, st, n, found["RGBLIGHTING"]))
    # an entry ending exactly at the end of the file is fine
    data = raw_with_dir([(b"X", ("abs", plen - 8), 8, b"")] + good)
    st, n, found, *_ = drv.one(data, 12, ["X"])
    expect(st == "ok" and found["X"] == (plen - 8, 8), "bad: a lump ending at the last byte refused")

    # rgb sizes
    for monolen, size, want in ((12, 36, 12), (12, 33, -1), (12, 39, -1), (0, 35, -1), (0, 36, 12),
                                (5, 15, 5)):
        bsp = base_bsp(lightlen=monolen)
        bsp.bspx = [("RGBLIGHTING", bytes(range(size)))]
        _, _, _, rgb, _ = drv.one(bsp.write(), monolen)
        expect(rgb[0] == want, "rgb: %d bytes against a %d-byte white lump gave %d, want %d"
               % (size, monolen, rgb[0], want))

    # random corruption: never a read outside, never a lump outside
    rng = random.Random(1304)
    bsp = base_bsp()
    bsp.bspx = [("RGBLIGHTING", bytes(36)), ("LMSHIFT", b"\4" * 9), ("LIGHTINGDIR", bytes(36))]
    seed = bsp.write()
    names = ["RGBLIGHTING", "LMSHIFT", "LIGHTINGDIR"]
    cases = []
    for _ in range(5000):
        d = bytearray(seed)
        for _ in range(rng.randint(1, 4)):
            k = rng.randrange(len(d) - 140) + 124 if rng.random() < 0.8 else rng.randrange(len(d))
            d[k] = rng.randrange(256)
        if rng.random() < 0.2:
            d = d[:rng.randrange(124, len(d))]
        cases.append(bytes(d))
    for st, n, found, rgb, _ in drv.many([(d, 12, names) for d in cases]):
        for name in names:
            expect(found[name] != "OUTSIDE", "random: %s returned outside the file" % name)


# ---------------------------------------------------------------------------
# gl_model.c's pieces, lifted out as written

GL_SHIM = r"""
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bspx.h"
typedef unsigned char byte;
typedef int qboolean;
#define true 1
#define false 0
#define MAXLIGHTMAPS 4
#define MAX_QPATH 64
#define q_min(a, b)	(((a) < (b)) ? (a) : (b))
#define q_max(a, b)	(((a) > (b)) ? (a) : (b))
typedef struct { int fileofs, filelen; } lump_t;
@MSURFLM@
typedef struct { int extents[2]; byte styles[MAXLIGHTMAPS]; const msurflm_t *lm; } msurface_t;
typedef struct { char name[MAX_QPATH]; byte *lightdata; qboolean haslit; } qmodel_t;
static struct { int integer; } gl_coloredlight;
static qmodel_t	model, *loadmodel = &model;
static byte	*mod_base;
static bspx_t	mod_bspx;
static long	mod_lightsamples;
static char	printed[4096];
static void Con_Printf (const char *fmt, ...)
{
	va_list	a;
	va_start (a, fmt);
	vsnprintf (printed + strlen (printed), sizeof(printed) - strlen (printed), fmt, a);
	va_end (a);
}
#define Con_DPrintf(...) ((void)0)
#define Con_Diagf(...) ((void)0)
static void *Hunk_AllocName (long size, const char *name) { (void) name; return calloc (1, size + 1); }
"""

GL_DRIVER = r"""
static int	fails;
#define CHECK(c, ...) do { if (!(c)) { printf ("FAIL: " __VA_ARGS__); printf ("\n"); fails++; } } while (0)

/* the .lit path's blend, as it read before it was lifted out of
 * Mod_LoadLighting (the oracle for Mod_BlendColoredLight) */
static void OldBlend (byte *data, const byte *white, long filelen)
{
	int	min_light = 8;
	int	k = 0;
	long	i, j;
	int	r, g, b;
	float	l2lc = 0, lc = 0, li = 0;
	for (i = 0, j = 0, k = 0; i < filelen * 3; i += 3, j += 3)
	{
		r = q_max(data[8+i  ], min_light);
		g = q_max(data[8+i+1], min_light);
		b = q_max(data[8+i+2], min_light);
		lc = (r + g + b) / 3.0f;
		li = (float) white[k];
		if (li == 0)
			li = min_light;
		if (lc == 0)
			lc = min_light;
		l2lc = li / lc;
		if (l2lc < 1.5f)
			l2lc = 1.0f;
		data[8+j]   = (byte) q_min (q_max(ceil(r*l2lc), min_light), 255);
		data[8+j+1] = (byte) q_min (q_max(ceil(g*l2lc), min_light), 255);
		data[8+j+2] = (byte) q_min (q_max(ceil(b*l2lc), min_light), 255);
		k++;
	}
}

/* a file: header with LIGHTING at 124+.., then BSPX holding RGBLIGHTING */
static unsigned char	file[65536];
static const char *lighting_name = "RGBLIGHTING";
static long build (int monolen, const byte *mono, int rgblen, const byte *rgb)
{
	long	p = 124, d;
	memset (file, 0, sizeof(file));
	memcpy (file, "\x1d\0\0\0", 4);
	if (monolen)
	{
		int	ofs = 124;
		memcpy (file + 4 + 8 * 8, &ofs, 4);
		memcpy (file + 4 + 8 * 8 + 4, &monolen, 4);
		memcpy (file + p, mono, monolen);
		p += monolen;
	}
	p = (p + 3) & ~3L;
	d = p;
	memcpy (file + d, "BSPX\1\0\0\0", 8);
	memcpy (file + d + 8, lighting_name, strlen (lighting_name));
	{
		unsigned	ofs = d + 40, len = rgblen;
		memcpy (file + d + 32, &ofs, 4);
		memcpy (file + d + 36, &len, 4);
	}
	memcpy (file + d + 40, rgb, rgblen);
	return d + 40 + rgblen;
}

static qboolean load (int coloured, int monolen, const byte *mono, int rgblen, const byte *rgb, lump_t *l)
{
	long	size = build (monolen, mono, rgblen, rgb);
	int	lumps[30];
	memcpy (lumps, file + 4, sizeof(lumps));
	BSPX_Setup (&mod_bspx, file, size, lumps, 15);
	mod_base = file;
	l->fileofs = monolen ? 124 : 0;
	l->filelen = monolen;
	gl_coloredlight.integer = coloured;
	loadmodel->lightdata = NULL;
	loadmodel->haslit = false;
	mod_lightsamples = 0;
	printed[0] = 0;
	return Mod_LoadBSPXLighting (l);
}

int main (void)
{
	byte	mono[300], rgb[900], expect[908];
	lump_t	l;
	int	i, c;

	srand (1304);
	for (i = 0; i < 300; i++)
		mono[i] = rand () & 255;
	for (i = 0; i < 900; i++)
		rgb[i] = (rand () % 3) ? rand () & 255 : 0;

	/* light */
	CHECK (load (1, 300, mono, 900, rgb, &l), "coloured 1 refused a good lump");
	CHECK (loadmodel->lightdata && !memcmp (loadmodel->lightdata, rgb, 900), "coloured 1 did not copy the lump");
	CHECK (loadmodel->haslit, "coloured 1 did not mark the map lit");
	CHECK (mod_lightsamples == 300, "coloured 1 left %ld samples", mod_lightsamples);
	CHECK (load (1, 0, mono, 900, rgb, &l) && mod_lightsamples == 300, "coloured 1 with no white lump");

	CHECK (!load (0, 300, mono, 900, rgb, &l) && !loadmodel->lightdata && !loadmodel->haslit,
	       "coloured 0 must keep the map's own white lump");
	CHECK (load (0, 0, mono, 900, rgb, &l), "coloured 0 with no white lump refused the lump");
	for (i = c = 0; i < 300; i++)
	{
		byte	m = q_max (rgb[3*i], q_max (rgb[3*i+1], rgb[3*i+2]));
		c += loadmodel->lightdata[3*i] != m || loadmodel->lightdata[3*i+1] != m ||
		     loadmodel->lightdata[3*i+2] != m;
	}
	CHECK (!c, "coloured 0 with no white lump: %d samples are not the largest channel, grey", c);
	CHECK (!loadmodel->haslit, "grey light marked the map lit");
	CHECK (mod_lightsamples == 300, "grey light left %ld samples", mod_lightsamples);

	CHECK (load (2, 300, mono, 900, rgb, &l), "coloured 2 refused a good lump");
	memcpy (expect + 8, rgb, 900);
	OldBlend (expect, mono, 300);
	CHECK (!memcmp (loadmodel->lightdata, expect + 8, 900), "coloured 2 does not blend as the .lit path did");
	CHECK (loadmodel->haslit, "coloured 2 did not mark the map lit");
	CHECK (load (2, 0, mono, 900, rgb, &l) && !memcmp (loadmodel->lightdata, rgb, 900),
	       "coloured 2 with no white lump has nothing to blend with");

	CHECK (!load (1, 300, mono, 897, rgb, &l) && !loadmodel->lightdata, "a short lump was taken");
	CHECK (strstr (printed, "RGBLIGHTING is 897 bytes, not 900"), "a short lump was not reported: \"%s\"", printed);
	CHECK (!load (1, 0, mono, 899, rgb, &l) && !loadmodel->lightdata, "a lump of no whole samples was taken");

	{
		/* Little-endian RGB9E5: 1, 1/2, 1/4; a rounding tie and
		 * saturation; the smallest and largest shared exponents. */
		const byte packed[] = {0,1,1,129, 1,254,3,128, 255,255,255,7, 0,2,0,248};
		const byte colour[] = {128,64,32, 1,255,0, 0,0,0, 0,255,0};
		const byte grey[] = {128,128,128, 255,255,255, 0,0,0, 255,255,255};
		lighting_name = "LIGHTING_E5BGR9";
		CHECK (load (1, 4, mono, 16, packed, &l) && mod_lightsamples == 4 &&
		       loadmodel->haslit && !memcmp (loadmodel->lightdata, colour, 12), "packed RGB");
		memcpy (expect + 8, colour, 12);
		OldBlend (expect, mono, 4);
		CHECK (load (2, 4, mono, 16, packed, &l) &&
		       !memcmp (loadmodel->lightdata, expect + 8, 12), "packed blend");
		CHECK (load (0, 0, mono, 16, packed, &l) && !loadmodel->haslit &&
		       !memcmp (loadmodel->lightdata, grey, 12), "packed white fallback");
		CHECK (!load (0, 4, mono, 16, packed, &l), "packed replaced native white");
		CHECK (!load (1, 3, mono, 16, packed, &l), "packed count mismatch");
		CHECK (!load (1, 0, mono, 15, packed, &l), "packed partial sample");
		lighting_name = "RGBLIGHTING";
	}

	/* the blend helper against the old loop on random data, every white level */
	for (c = 0; c < 20; c++)
	{
		byte	w[256], a[768], b[776];
		for (i = 0; i < 256; i++)
			w[i] = (byte)(i + c);
		for (i = 0; i < 768; i++)
			a[i] = rand () & 255;
		memcpy (b + 8, a, 768);
		Mod_BlendColoredLight (a, w, 256);
		OldBlend (b, w, 256);
		CHECK (!memcmp (a, b + 8, 768), "blend round %d differs from the .lit path's loop", c);
	}

	/* faces */
	{
		static byte	data[3000];
		msurface_t	s;
		loadmodel->lightdata = data;
		mod_lightsamples = 1000;
		s.extents[0] = 16 * 9;		/* 10 wide */
		s.extents[1] = 16 * 4;		/* 5 tall: 50 a style */
		memset (s.styles, 255, 4);
		s.styles[0] = 0; s.styles[1] = 5;
		CHECK (Mod_FaceSamples (&s, 900) == data + 2700, "two styles ending at the last sample refused");
		CHECK (!Mod_FaceSamples (&s, 901), "two styles one sample past the end kept");
		CHECK (!Mod_FaceSamples (&s, 1000), "an offset at the end kept");
		CHECK (!Mod_FaceSamples (&s, 5000), "an offset past the end kept");
		CHECK (!Mod_FaceSamples (&s, -2), "a negative offset kept");
		CHECK (!Mod_FaceSamples (&s, -1), "-1 is no lightmap");
		s.styles[2] = 7;
		CHECK (!Mod_FaceSamples (&s, 900), "a third style was not counted");
		CHECK (Mod_FaceSamples (&s, 850) == data + 2550, "three styles that fit refused");
		s.styles[1] = 255;
		CHECK (Mod_FaceSamples (&s, 950) == data + 2850, "styles must stop at the first 255");
		s.extents[0] = 16 * 65535;	/* 65536 squared is 2^32 */
		s.extents[1] = 16 * 65535;
		CHECK (!Mod_FaceSamples (&s, 0), "a huge TEX_SPECIAL-sized face overflowed into a fit");
		memset (s.styles, 255, 4);
		CHECK (Mod_FaceSamples (&s, 1000) == data + 3000, "a face with no styles needs no samples");
	}

	printf (fails ? "%d failed\n" : "ok\n", fails);
	return fails != 0;
}
"""


def check_gl(cc, td, texts):
    g = texts[GLMOD]
    parts = [block(g, "static byte *Mod_FaceSamples (", GLMOD),
             block(g, "static void Mod_BlendColoredLight (", GLMOD),
             block(g, "static qboolean Mod_LoadBSPXLighting (", GLMOD)]
    src = Path(td) / "glmod.c"
    h = texts[GLMODH]
    lm = h[h.index("typedef struct msurflm_s"):h.index("typedef struct msurface_s")]
    src.write_text(GL_SHIM.replace("@MSURFLM@", lm) + "\n".join(parts) + GL_DRIVER)
    exe = Path(td) / "glmod"
    bx = Path(td) / "bspx.c"
    bx.write_text(texts[BSPXC])
    (Path(td) / "bspx.h").write_text(texts[BSPXH])
    r = subprocess.run([cc, "-std=gnu11", "-O1", "-w", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                        "-I", td, "-o", str(exe), str(src), str(bx), "-lm"], capture_output=True, text=True)
    if r.returncode:
        raise Fail("does not build: gl_model.c pieces:\n" + r.stderr[-2000:])
    r = subprocess.run([str(exe)], capture_output=True, text=True, env=ASAN_ENV)
    if r.returncode or "ok" not in r.stdout:
        raise Fail("gl_model.c pieces:\n" + r.stdout + r.stderr[-1500:])


def check_pins(texts):
    g = texts[GLMOD]
    ll = block(g, "static void Mod_LoadLighting (", GLMOD)
    lit = ll.find('".lit"')
    internal = ll.find("  _load_internal:\n\tif (Mod_LoadBSPXLighting (l))\n\t\treturn;")
    expect(lit > 0 and internal > lit, "gl_model.c: the lump must be read only once no .lit loaded "
                                       "(after _load_internal:)")
    for ret in ("mod_lightsamples = (litsize - 8) / 3;", "mod_lightsamples = l->filelen;"):
        expect(ret in ll, "gl_model.c: Mod_LoadLighting does not set `%s`" % ret)
    expect(ll.count("mod_lightsamples = (litsize - 8) / 3;") == 2 and ll.count("mod_lightsamples = l->filelen;") == 2,
           "gl_model.c: every Mod_LoadLighting exit must set mod_lightsamples")
    expect("Mod_BlendColoredLight (data + 8, mod_base + l->fileofs, l->filelen);" in ll,
           "gl_model.c: the .lit blend must go through Mod_BlendColoredLight")
    expect("litsize < 8 ||" in ll, "gl_model.c: a .lit shorter than its header must be refused")
    bm = block(g, "static void Mod_LoadBrushModel (", GLMOD)
    setup = bm.find("Mod_SetupBSPX (mod, buffer, filesize, header);")
    light = bm.find("Mod_LoadLighting (&header->lumps[LUMP_LIGHTING]);")
    swap = bm.find("is outside the file")
    expect(0 < swap < setup < light, "gl_model.c: BSPX must be set up after the lump checks, before the lighting")
    expect("\tmemset (&mod_bspx, 0, sizeof(mod_bspx));" in bm[bm.rindex("Mod_LoadLighting"):],
           "gl_model.c: the directory must be forgotten when the load ends")
    fl = block(g, "static void Mod_FaceLighting (", GLMOD)
    expect(fl.count("s->samples = Mod_FaceSamples (s, ") == 3,
           "gl_model.c: every face's samples must go through Mod_FaceSamples")
    for rel in (SWMOD, SVMOD):
        t = texts[rel]
        ml = block(t, "static void Mod_LoadLighting (", rel)
        expect("BSPX_RGBLighting (&mod_bspx, 0, &rgb);" in ml and "BSPX_RGBToMono (rgb, loadmodel->lightdata, n);" in ml,
               "%s: no white light made from RGBLIGHTING when the map has none" % rel)
        bm = block(t, "static void Mod_LoadBrushModel (", rel)
        expect(0 < bm.find("\tif (BSPX_Setup (&mod_bspx, buffer, filesize,") < bm.find("Mod_LoadLighting (&header"),
               "%s: BSPX must be set up before the lighting" % rel)
        expect(bm.rstrip("}\n\t ").endswith("memset (&mod_bspx, 0, sizeof(mod_bspx));"),
               "%s: the directory must be forgotten when the load ends" % rel)
    cm = texts[CMAKE]
    common = cm[cm.index("set(COMMON_SOURCES"):]
    common = common[:common.index("\n)")]
    expect("${COMMONDIR}/bspx.c" in common, "CMakeLists: bspx.c is not in COMMON_SOURCES (client, h2ded)")
    hw = cm[cm.index("set(HWSV_SOURCES"):]
    hw = hw[:hw.index("\n    )")]
    expect("${COMMONDIR}/bspx.c" in hw, "CMakeLists: bspx.c is not in HWSV_SOURCES")
    u = texts[USAGE]
    expect("RGBLIGHTING" in u and "BSPX" in u, "USAGE.md: BSPX lighting is not documented")


def build_parser(cc, td, texts):
    (Path(td) / "bspx.c").write_text(texts[BSPXC])
    (Path(td) / "bspx.h").write_text(texts[BSPXH])
    (Path(td) / "drv.c").write_text(DRIVER)
    exe = Path(td) / "drv"
    r = subprocess.run([cc, "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-fsanitize=address,undefined",
                        "-fno-sanitize-recover=all", "-I", td, "-o", str(exe),
                        str(Path(td) / "drv.c"), str(Path(td) / "bspx.c")], capture_output=True, text=True)
    if r.returncode:
        raise Fail("does not build: bspx.c:\n" + r.stderr[-2000:])
    return exe


def run_all(cc, td, texts, quick=False):
    check_pins(texts)
    check_gl(cc, td, texts)
    exe = build_parser(cc, td, texts)
    check_parser(Driver(exe, td))


MUTANTS = [
    (BSPXC, "setup: no alignment", "end = (end + 3) & ~3LL;", "end = end;"),
    (BSPXC, "setup: empty lumps move the directory", "		if (len <= 0)\n			continue;\n", ""),
    (BSPXC, "setup: no room check for the id", "	if (end > size || size - end < 8)\n		return BSPX_NONE;\n", ""),
    (BSPXC, "setup: no count check", "	if (count > (size - end - 8) / BSPX_ENTRYSIZE)\n		return BSPX_BAD;\n", ""),
    (BSPXC, "setup: count check off by one entry",
     "	if (count > (size - end - 8) / BSPX_ENTRYSIZE)", "	if (count > (size - end - 8) / BSPX_ENTRYSIZE + 1)"),
    (BSPXC, "setup: FTEQW's wrapping sum",
     "		if (ofs > size || len > size - ofs)\n			return BSPX_BAD;",
     "		if ((unsigned int)(ofs + len) > (unsigned int) size)\n			return BSPX_BAD;"),
    (BSPXC, "setup: entries not checked", "		if (ofs > size || len > size - ofs)\n			return BSPX_BAD;\n", ""),
    (BSPXC, "setup: last byte refused", "		if (ofs > size || len > size - ofs)\n			return BSPX_BAD;",
     "		if (ofs > size || len >= size - ofs)\n			return BSPX_BAD;"),
    (BSPXC, "setup: 32-bit offsets on win64",
     "		long long	ofs = BSPX_ReadU32 (e + BSPX_NAMELEN);",
     "		int	ofs = (int) BSPX_ReadU32 (e + BSPX_NAMELEN);"),
    (BSPXC, "setup: bad keeps the directory", "	bx->dir = file + end + 8;\n	bx->numlumps = (int) count;\n	return BSPX_OK;",
     "	return BSPX_OK;"),
    (BSPXC, "find: prefix match", "		if (strncmp ((const char *) e, name, BSPX_NAMELEN))",
     "		if (strncmp ((const char *) e, name, strlen (name)))"),
    (BSPXC, "find: last of a name wins", "		*size = (long) BSPX_ReadU32 (e + BSPX_NAMELEN + 4);\n		if (!*size)\n			return NULL;\n		return bx->base + BSPX_ReadU32 (e + BSPX_NAMELEN);\n	}\n	return NULL;",
     "		*size = (long) BSPX_ReadU32 (e + BSPX_NAMELEN + 4);\n		if (!*size)\n			return NULL;\n		if (i + 1 < bx->numlumps && !strncmp ((const char *) e + BSPX_ENTRYSIZE, name, BSPX_NAMELEN)) continue;\n		return bx->base + BSPX_ReadU32 (e + BSPX_NAMELEN);\n	}\n	return NULL;"),
    (BSPXC, "find: empty lumps found", "		if (!*size)\n			return NULL;\n", ""),
    (BSPXC, "rgb: any size with a white lump", "	if (monolen > 0 ? size != monolen * 3 : size % 3)",
     "	if (size % 3)"),
    (BSPXC, "rgb: no white lump refused", "	if (monolen > 0 ? size != monolen * 3 : size % 3)",
     "	if (size != monolen * 3)"),
    (BSPXC, "mono: average", "		if (rgb[2] > m)\n			m = rgb[2];\n", ""),
    (GLMOD, "faces: no bound", "	if (lightofs < 0 || lightofs > mod_lightsamples || size > mod_lightsamples - lightofs)",
     "	if (lightofs < 0)"),
    (GLMOD, "faces: one style", "	size = (long long)SURF_LMWIDTH (s) * SURF_LMHEIGHT (s) * maps;",
     "	size = (long long)SURF_LMWIDTH (s) * SURF_LMHEIGHT (s);"),
    (GLMOD, "faces: 32-bit size", "	size = (long long)SURF_LMWIDTH (s) * SURF_LMHEIGHT (s) * maps;",
     "	size = (int)(SURF_LMWIDTH (s) * SURF_LMHEIGHT (s) * maps);"),
    (GLMOD, "faces: styles past 255", "	for (maps = 0; maps < MAXLIGHTMAPS && s->styles[maps] != 255; maps++)",
     "	for (maps = 0; maps < MAXLIGHTMAPS && s->styles[maps] != 255 + 1; maps++)"),
    (GLMOD, "light: white kept despite colour", "	if (!gl_coloredlight.integer && l->filelen)\n		return false;\n", ""),
    (GLMOD, "light: grey from the average",
     "			out[0] = out[1] = out[2] = mono[i];", "			out[0] = out[1] = out[2] = (rgb[3*i] + rgb[3*i+1] + rgb[3*i+2]) / 3;"),
    (GLMOD, "light: not marked lit", "	memcpy (loadmodel->lightdata, rgb, n * 3);\n	loadmodel->haslit = true;",
     "	memcpy (loadmodel->lightdata, rgb, n * 3);"),
    (GLMOD, "light: no blend", "	if (gl_coloredlight.integer == 2 && l->filelen)", "	if (0)"),
    (GLMOD, "light: wrong size taken", "	if (n < 0)\n	{", "	if (n < 0 && 0)\n	{"),
    (GLMOD, "blend: ceil dropped", "		rgb[0] = (byte) q_min (q_max(ceil(r*l2lc), min_light), 255);",
     "		rgb[0] = (byte) q_min (q_max(r*l2lc, min_light), 255);"),
    (GLMOD, "wiring: BSPX before .lit", "  _load_internal:\n	if (Mod_LoadBSPXLighting (l))\n		return;\n",
     "  _load_internal:\n"),
    (GLMOD, "wiring: directory kept", "	/* The directory points into the load buffer, which the caller frees. */\n	memset (&mod_bspx, 0, sizeof(mod_bspx));\n",
     "	/* The directory points into the load buffer, which the caller frees. */\n"),
    (SWMOD, "software: no white from RGB", "BSPX_RGBToMono (rgb, loadmodel->lightdata, n);", "(void)rgb;"),
    (SVMOD, "server: no setup", "	if (BSPX_Setup (&mod_bspx, buffer, filesize, (const int *) header->lumps,",
     "	if (0 && BSPX_Setup (&mod_bspx, buffer, filesize, (const int *) header->lumps,"),
    (CMAKE, "cmake: hwsv without bspx.c", "        ${COMMONDIR}/sv_model.c\n        ${COMMONDIR}/bspx.c\n",
     "        ${COMMONDIR}/sv_model.c\n"),
]


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: needs a C compiler")
    base = {f: read(f) for f in FILES}
    with tempfile.TemporaryDirectory() as td:
        try:
            run_all(cc, td, base)
        except Fail as f:
            sys.exit("FAIL: BSPX (#1304 L4):\n" + str(f))
        blind = []
        for rel, name, old, new in MUTANTS:
            if base[rel].count(old) != 1:
                sys.exit("FAIL: mutant %r: anchor found %d times in %s, want 1" % (name, base[rel].count(old), rel))
            texts = dict(base)
            texts[rel] = base[rel].replace(old, new)
            try:
                run_all(cc, td, texts)
                blind.append(name)
            except Fail as f:
                if str(f).startswith("does not build"):
                    blind.append(name + " (does not build)")
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
    print("PASS BSPX (#1304 L4): the directory is found 4-aligned past the standard lumps, by whole names, "
          "first of a name winning; bad, wrapping and truncated directories are ignored whole and nothing is "
          "ever read outside the file (ASan, 5000 corruptions); RGBLIGHTING is taken only at the right size, "
          "after a .lit, grey as the compiler makes it, blended as the .lit was; face lightmaps stay inside "
          "the samples; %d mutants caught" % len(MUTANTS))


if __name__ == "__main__":
    main()
