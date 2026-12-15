/* Standalone check of img_load.c's replacement search: which files are
 * probed, in what order, and which one wins.  Issue #785 added the jsHexen2
 * texture-pack layouts -- .jpg images, sprite frames as models/<spr>_<n>,
 * and the classic sky as <sky>_solid / <sky>_alpha -- on top of the existing
 * per-map-then-shared world texture search.
 *
 * The filesystem is a stub rooted at a scratch directory this program fills
 * itself, so every probe is recorded and the test can assert the exact
 * sequence.  Images are written with stb_image_write at run time: no binary
 * fixtures in the tree.  Exits 1 on any mismatch.  Build recipe in README.md.
 */
#include "quakedef.h"
#include "img_load.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <ftw.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

/* --- stubs ------------------------------------------------------------- */

static char	root[512];

#define MAX_PROBES	64
static char	probes[MAX_PROBES][MAX_OSPATH];
static int	numprobes;

static void Probe (const char *path)
{
	if (numprobes < MAX_PROBES)
		q_strlcpy (probes[numprobes], path, MAX_OSPATH);
	numprobes++;
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	(void) flags; (void) fmt;
}

long FS_OpenFileHandle_Silent (const char *filename, fshandle_t *fh, unsigned int *path_id)
{
	char	full[1024];
	FILE	*f;
	long	n;

	(void) path_id;
	Probe (filename);
	snprintf (full, sizeof(full), "%s/%s", root, filename);
	f = fopen (full, "rb");
	if (!f)
		return -1;
	fseek (f, 0, SEEK_END);
	n = ftell (f);
	fseek (f, 0, SEEK_SET);
	memset (fh, 0, sizeof(*fh));
	fh->file = f;
	fh->length = n;
	return n;
}

size_t FS_fread (void *ptr, size_t size, size_t nmemb, fshandle_t *fh)
{
	return fread (ptr, size, nmemb, fh->file);
}

int FS_fgetc (fshandle_t *fh)
{
	return fgetc (fh->file);
}

int FS_fseek (fshandle_t *fh, long offset, int whence)
{
	return fseek (fh->file, offset, whence);
}

int FS_fclose (fshandle_t *fh)
{
	if (fh->file)
		fclose (fh->file);
	fh->file = NULL;
	return 0;
}

/* The container loaders live in img_dds.c; only the probe matters here. */
qboolean IMG_LoadDDS (const char *filename, imgreplace_t *out) { (void) out; Probe (filename); return false; }
qboolean IMG_LoadKTX (const char *filename, imgreplace_t *out) { (void) out; Probe (filename); return false; }

unsigned int	d_8to24table[256];
GLint		gl_max_size = 4096;
cvar_t		r_external_textures;	/* only .integer is read; main sets it */

/* --- helpers ----------------------------------------------------------- */

static int	failures;

static void Check (int cond, const char *what)
{
	if (!cond)
	{
		fprintf (stderr, "FAIL: %s\n", what);
		failures++;
	}
}

static void MkdirP (const char *rel)
{
	char	path[1024], *p;

	snprintf (path, sizeof(path), "%s/%s", root, rel);
	for (p = path + strlen (root) + 1; *p; p++)
	{
		if (*p == '/')
		{
			*p = '\0';
			mkdir (path, 0755);
			*p = '/';
		}
	}
	mkdir (path, 0755);
}

/* A 4x4 image of one colour, written in the format its extension names. */
static void WriteImage (const char *rel, byte r, byte g, byte b, byte a)
{
	char	path[1024], dir[1024], *slash;
	byte	px[4 * 4 * 4];
	int	i, ok = 0;
	const char	*ext;

	q_strlcpy (dir, rel, sizeof(dir));
	slash = strrchr (dir, '/');
	if (slash)
	{
		*slash = '\0';
		MkdirP (dir);
	}

	for (i = 0; i < 16; i++)
	{
		px[i * 4 + 0] = r;
		px[i * 4 + 1] = g;
		px[i * 4 + 2] = b;
		px[i * 4 + 3] = a;
	}

	snprintf (path, sizeof(path), "%s/%s", root, rel);
	ext = strrchr (rel, '.');
	if (!strcmp (ext, ".png"))
		ok = stbi_write_png (path, 4, 4, 4, px, 16);
	else if (!strcmp (ext, ".tga"))
		ok = stbi_write_tga (path, 4, 4, 4, px);
	else if (!strcmp (ext, ".jpg"))
		ok = stbi_write_jpg (path, 4, 4, 4, px, 95);	/* alpha dropped */
	if (!ok)
	{
		fprintf (stderr, "cannot write fixture %s\n", path);
		exit (2);
	}
}

static void ResetProbes (void)
{
	numprobes = 0;
}

static int ProbeIs (int i, const char *expect)
{
	return i < numprobes && i < MAX_PROBES && !strcmp (probes[i], expect);
}

static void DumpProbes (void)
{
	int	i;

	for (i = 0; i < numprobes && i < MAX_PROBES; i++)
		fprintf (stderr, "  probe %d: %s\n", i, probes[i]);
}

/* JPEG is lossy: a solid colour comes back within a few levels. */
static int Near (int got, int want)
{
	return got >= want - 8 && got <= want + 8;
}

/* --- cases ------------------------------------------------------------- */

static void Case_WorldProbeOrder (void)
{
	static const char *expect[] = {
		"textures/demo1/rtex008.dds", "textures/demo1/rtex008.ktx",
		"textures/demo1/rtex008.png", "textures/demo1/rtex008.tga",
		"textures/demo1/rtex008.jpg", "textures/demo1/rtex008.pcx",
		"textures/rtex008.dds", "textures/rtex008.ktx",
		"textures/rtex008.png", "textures/rtex008.tga",
		"textures/rtex008.jpg", "textures/rtex008.pcx",
	};
	imgreplace_t	rep;
	int		i, ok = 1;

	ResetProbes ();
	Check (!IMG_LoadReplacement ("rtex008", "maps/demo1.bsp", true, &rep),
	       "world: nothing on disk, nothing found");
	ok = (numprobes == (int)(sizeof(expect) / sizeof(expect[0])));
	for (i = 0; ok && i < numprobes; i++)
		ok = ProbeIs (i, expect[i]);
	if (!ok)
		DumpProbes ();
	Check (ok, "world: per-map then shared, dds ktx png tga jpg pcx in each");
}

static void Case_LiquidName (void)
{
	imgreplace_t	rep;

	ResetProbes ();
	IMG_LoadReplacement ("*rtex346", NULL, false, &rep);
	Check (ProbeIs (0, "textures/#rtex346.png"), "liquid: '*' is written '#'");
}

static void Case_JpgDecodes (void)
{
	imgreplace_t	rep;

	WriteImage ("textures/demo1/wall.jpg", 200, 40, 40, 255);
	Check (IMG_LoadReplacement ("wall", "maps/demo1.bsp", true, &rep),
	       "jpg: per-map .jpg is found");
	if (rep.rgba)
	{
		Check (rep.width == 4 && rep.height == 4, "jpg: dimensions");
		Check (!rep.has_alpha, "jpg: never has alpha");
		Check (Near (rep.rgba[0], 200) && Near (rep.rgba[1], 40) && Near (rep.rgba[2], 40),
		       "jpg: colour survives the decode");
		Check (rep.rgba[3] == 255, "jpg: alpha is opaque");
	}
	IMG_FreeReplacement (&rep);
}

static void Case_JpgRanksBelowPngAndTga (void)
{
	imgreplace_t	rep;

	WriteImage ("textures/both.jpg", 255, 0, 0, 255);
	WriteImage ("textures/both.png", 0, 255, 0, 255);
	Check (IMG_LoadReplacement ("both", NULL, true, &rep) && rep.rgba &&
	       rep.rgba[1] == 255 && rep.rgba[0] == 0, "order: .png beats .jpg");
	IMG_FreeReplacement (&rep);

	WriteImage ("textures/both2.jpg", 255, 0, 0, 255);
	WriteImage ("textures/both2.tga", 0, 0, 255, 255);
	Check (IMG_LoadReplacement ("both2", NULL, true, &rep) && rep.rgba &&
	       rep.rgba[2] == 255 && rep.rgba[0] == 0, "order: .tga beats .jpg");
	IMG_FreeReplacement (&rep);

	/* Directory beats format: a per-map .jpg wins over a shared .png. */
	WriteImage ("textures/demo2/both.jpg", 255, 0, 0, 255);
	Check (IMG_LoadReplacement ("both", "maps/demo2.bsp", true, &rep) && rep.rgba &&
	       Near (rep.rgba[0], 255) && Near (rep.rgba[1], 0), "order: per-map .jpg beats shared .png");
	IMG_FreeReplacement (&rep);
}

/* Top row red, the rest blue, as type 2 and as type 10 (RLE).  Both decode,
 * and both come out top row first: the RLE path goes through stb_image, and
 * a flipped image there would only show as upside-down art in game. */
static void Case_TgaTypes (void)
{
	static const struct { const char *rel; int rle; byte bpp; } cases[] = {
		{ "textures/raw24.tga", 0, 3 }, { "textures/raw32.tga", 0, 4 },
		{ "textures/rle24.tga", 1, 3 }, { "textures/rle32.tga", 1, 4 },
	};
	char		path[1024], name[64];
	byte		px[4 * 4 * 4];
	imgreplace_t	rep;
	int		c, i;

	for (c = 0; c < (int)(sizeof(cases) / sizeof(cases[0])); c++)
	{
		for (i = 0; i < 16; i++)
		{
			byte	*p = px + i * cases[c].bpp;
			p[0] = (i < 4) ? 255 : 0;
			p[1] = 0;
			p[2] = (i < 4) ? 0 : 255;
			if (cases[c].bpp == 4)
				p[3] = 200;
		}
		snprintf (path, sizeof(path), "%s/%s", root, cases[c].rel);
		stbi_write_tga_with_rle = cases[c].rle;
		if (!stbi_write_tga (path, 4, 4, cases[c].bpp, px))
		{
			fprintf (stderr, "cannot write fixture %s\n", path);
			exit (2);
		}

		/* textures/<name>.tga -> <name> */
		q_strlcpy (name, cases[c].rel + 9, sizeof(name));
		name[strlen (name) - 4] = '\0';
		if (!IMG_LoadReplacement (name, NULL, true, &rep) || !rep.rgba)
		{
			fprintf (stderr, "FAIL: tga: %s did not decode\n", cases[c].rel);
			failures++;
			continue;
		}
		Check (rep.rgba[0] == 255 && rep.rgba[2] == 0, "tga: top row first");
		Check (rep.rgba[15 * 4 + 2] == 255 && rep.rgba[15 * 4 + 0] == 0, "tga: bottom row last");
		Check (rep.has_alpha == (cases[c].bpp == 4), "tga: alpha follows the pixel depth");
		Check (rep.rgba[3] == (cases[c].bpp == 4 ? 200 : 255), "tga: alpha value");
		IMG_FreeReplacement (&rep);
	}
	stbi_write_tga_with_rle = 0;
}

/* The raw TGA decoder's 4096 cap must not reject the variants stb_image
 * decodes, and a truncated raw TGA must fail rather than convert the unread
 * tail of its pixel buffer. */
static void Case_TgaEdges (void)
{
	static const byte hdr[18] = {
		0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0,
		2, 0, 2, 0, 24, 0
	};
	static const byte px[3] = { 0, 0, 255 };
	char		path[1024];
	FILE		*f;
	imgreplace_t	rep;

	if (IMG_MAX_DECODE_DIM > 4096)
	{
		static byte row[4097 * 3];

		memset (row, 128, sizeof(row));
		MkdirP ("textures");
		snprintf (path, sizeof(path), "%s/textures/widerle.tga", root);
		stbi_write_tga_with_rle = 1;
		if (!stbi_write_tga (path, 4097, 1, 3, row))
		{
			fprintf (stderr, "cannot write fixture %s\n", path);
			exit (2);
		}
		stbi_write_tga_with_rle = 0;
		Check (IMG_LoadReplacement ("widerle", NULL, true, &rep) &&
		       rep.width == 4097 && rep.height == 1,
		       "tga: a 4097-wide RLE TGA reaches stb_image");
		IMG_FreeReplacement (&rep);
	}

	MkdirP ("textures");
	snprintf (path, sizeof(path), "%s/textures/truncated.tga", root);
	f = fopen (path, "wb");
	if (!f || fwrite (hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
	    fwrite (px, 1, sizeof(px), f) != sizeof(px))
	{
		fprintf (stderr, "cannot write fixture %s\n", path);
		exit (2);
	}
	fclose (f);
	Check (!IMG_LoadReplacement ("truncated", NULL, true, &rep),
	       "tga: a truncated raw TGA is refused");
}

/* A replacement suffix that cannot fit MAX_QPATH whole is not probed under
 * its truncated spelling. */
static void Case_LongReplacementNames (void)
{
	char		model[80], sky[64];
	imgreplace_t	rep, solid, alpha;

	memset (model, 'a', sizeof(model));
	memcpy (model, "models/", 7);
	strcpy (model + 62, ".spr");	/* base 62 + "_3" needs 65 with the NUL */
	ResetProbes ();
	Check (!IMG_LoadSpriteFrameReplacement (model, 3, &rep) && numprobes == 0,
	       "sprite: an overlong frame name probes nothing");

	memset (sky, 'a', sizeof(sky));
	sky[58] = '\0';			/* 58 + "_solid" needs 65 with the NUL */
	memset (&solid, 0xAA, sizeof(solid));
	memset (&alpha, 0xAA, sizeof(alpha));
	ResetProbes ();
	Check (!IMG_LoadSkyReplacement (sky, NULL, &solid, &alpha) &&
	       numprobes == 0 && solid.rgba == NULL && alpha.rgba == NULL,
	       "sky: an overlong layer name probes nothing");
}

static void Case_SpriteFrame (void)
{
	static const char *expect[] = {
		"models/bspark_3.png", "models/bspark_3.tga",
		"models/bspark_3.jpg", "models/bspark_3.pcx",
	};
	imgreplace_t	rep;
	int		i, ok;

	ResetProbes ();
	Check (!IMG_LoadSpriteFrameReplacement ("models/bspark.spr", 3, &rep),
	       "sprite: nothing on disk, nothing found");
	ok = (numprobes == 4);
	for (i = 0; ok && i < 4; i++)
		ok = ProbeIs (i, expect[i]);
	if (!ok)
		DumpProbes ();
	Check (ok, "sprite: models/<spr>_<n>, extension dropped, decoded formats only");

	/* Group member 2 of frame 1 is numbered 1*100+2 by Mod_LoadSpriteGroup. */
	WriteImage ("models/bspark_102.tga", 10, 20, 30, 128);
	Check (IMG_LoadSpriteFrameReplacement ("models/bspark.spr", 102, &rep) && rep.rgba &&
	       rep.has_alpha && rep.rgba[3] == 128, "sprite: group frame found with its alpha");
	IMG_FreeReplacement (&rep);

	/* A dot in a directory name is not the extension. */
	ResetProbes ();
	IMG_LoadSpriteFrameReplacement ("models/v1.0/flame", 0, &rep);
	Check (ProbeIs (0, "models/v1.0/flame_0.png"), "sprite: only the file's extension is dropped");
}

static void Case_Sky (void)
{
	imgreplace_t	solid, alpha;

	/* Only one layer anywhere: no replacement, nothing left allocated. */
	WriteImage ("textures/sky002_solid.tga", 0, 0, 80, 255);
	memset (&solid, 0xAA, sizeof(solid));
	Check (!IMG_LoadSkyReplacement ("sky002", "maps/village1.bsp", &solid, &alpha),
	       "sky: a lone _solid layer is not a replacement");
	Check (solid.rgba == NULL && alpha.rgba == NULL, "sky: nothing allocated on failure");

	/* jsHexen2's own pack ships _alpha per map and _solid only in the
	 * shared pool for some maps; both must still pair up. */
	WriteImage ("textures/sky001_solid.tga", 0, 0, 90, 255);
	WriteImage ("textures/village1/sky001_alpha.tga", 200, 200, 200, 0);
	Check (IMG_LoadSkyReplacement ("sky001", "maps/village1.bsp", &solid, &alpha),
	       "sky: per-map _alpha pairs with shared _solid");
	Check (solid.rgba && solid.rgba[2] == 90, "sky: _solid from textures/");
	Check (alpha.rgba && alpha.has_alpha && alpha.rgba[3] == 0, "sky: _alpha keeps its alpha");
	IMG_FreeReplacement (&solid);
	IMG_FreeReplacement (&alpha);
}

static void Case_2D (void)
{
	int		w, h;
	qboolean	a;
	byte		*data;

	WriteImage ("gfx/menu/conback.jpg", 30, 60, 90, 255);
	data = IMG_LoadExternalTexture ("gfx/menu/conback", &w, &h, &a);
	Check (data && w == 4 && !a && Near (data[2], 90), "2d: gfx/menu/conback.jpg is used as-is");
	free (data);
}

/* jsHexen2's TextEff/ effect maps (#808) are full paths from the gamedir, like
 * gfx/: never looked for under textures/, in whatever case the caller spells
 * the folder.  (On disk the case is FS_ResolveCasePath's, not this stub's.) */
static void Case_TextEff (void)
{
	static const char *expect[] = {
		"TextEff/caust07.png", "TextEff/caust07.tga",
		"TextEff/caust07.jpg", "TextEff/caust07.pcx",
	};
	int		w, h, i, ok;
	qboolean	a;
	byte		*data;

	WriteImage ("TextEff/caust00.tga", 10, 200, 30, 255);
	ResetProbes ();
	data = IMG_LoadExternalTexture ("TextEff/caust00", &w, &h, &a);
	Check (data && w == 4 && h == 4 && Near (data[1], 200),
	       "texteff: TextEff/caust00.tga is found as-is");
	Check (ProbeIs (0, "TextEff/caust00.png") && ProbeIs (1, "TextEff/caust00.tga"),
	       "texteff: probed in the gamedir root, png then tga");
	free (data);

	ResetProbes ();
	Check (!IMG_LoadExternalTexture ("TextEff/caust07", &w, &h, &a), "texteff: absent frame");
	ok = (numprobes == (int)(sizeof(expect) / sizeof(expect[0])));
	for (i = 0; ok && i < numprobes; i++)
		ok = ProbeIs (i, expect[i]);
	if (!ok)
		DumpProbes ();
	Check (ok, "texteff: an absent frame probes png tga jpg pcx there, and never textures/");

	ResetProbes ();
	IMG_LoadExternalTexture ("texteff/detail", &w, &h, &a);
	Check (ProbeIs (0, "texteff/detail.png"), "texteff: the folder is matched in any case");
}

static void Case_Disabled (void)
{
	imgreplace_t	rep;

	r_external_textures.integer = 0;
	ResetProbes ();
	Check (!IMG_LoadReplacement ("wall", "maps/demo1.bsp", true, &rep) && numprobes == 0,
	       "disabled: r_external_textures 0 probes nothing");
	Check (!IMG_LoadSpriteFrameReplacement ("models/bspark.spr", 102, &rep) && numprobes == 0,
	       "disabled: sprite frames follow the same switch");
	r_external_textures.integer = 1;
}

/* A 16-bit (A1R5G5B5) type 2 TGA, which stb_image_write cannot produce:
 * 2x2, top row red, bottom row blue, stored bottom-up. */
static void Case_Tga16 (void)
{
	static const byte hdr[18] = {
		0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0,
		2, 0, 2, 0, 16, 0
	};
	static const byte px[8] = {
		0x1f, 0x80, 0x1f, 0x80,		/* bottom row: blue, opaque */
		0x00, 0xfc, 0x00, 0xfc,		/* top row: red, opaque */
	};
	char		path[1024];
	FILE		*f;
	imgreplace_t	rep;

	MkdirP ("textures");
	snprintf (path, sizeof(path), "%s/textures/tga16.tga", root);
	f = fopen (path, "wb");
	if (!f || fwrite (hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
	    fwrite (px, 1, sizeof(px), f) != sizeof(px))
	{
		fprintf (stderr, "cannot write fixture %s\n", path);
		exit (2);
	}
	fclose (f);

	if (!IMG_LoadReplacement ("tga16", NULL, true, &rep) || !rep.rgba)
	{
		fprintf (stderr, "FAIL: tga: 16-bit type 2 did not decode\n");
		failures++;
		return;
	}
	Check (rep.width == 2 && rep.height == 2, "tga16: dimensions");
	Check (rep.rgba[0] > 200 && rep.rgba[2] < 50, "tga16: top row red");
	Check (rep.rgba[3 * 4 + 2] > 200 && rep.rgba[3 * 4 + 0] < 50, "tga16: bottom row blue");
	IMG_FreeReplacement (&rep);
}

/* STBI_MAX_DIMENSIONS: one past the cap is refused, the cap itself loads.
 * IMG_MAX_DECODE_DIM is 8192 natively and 4096 in the browser build; build
 * with -DIMG_MAX_DECODE_DIM=4096 to check the web value.  Height 1 keeps the
 * fixtures a few KB. */
static void Case_DimensionCap (void)
{
	static byte	row[(IMG_MAX_DECODE_DIM + 1) * 4];
	char		path[1024], name[64], what[128];
	imgreplace_t	rep;
	int		w, ok;

	memset (row, 128, sizeof(row));
	MkdirP ("textures");
	for (w = IMG_MAX_DECODE_DIM; w <= IMG_MAX_DECODE_DIM + 1; w++)
	{
		snprintf (path, sizeof(path), "%s/textures/wide%d.png", root, w);
		ok = stbi_write_png (path, w, 1, 4, row, w * 4);
		snprintf (path, sizeof(path), "%s/textures/widej%d.jpg", root, w);
		ok = ok && stbi_write_jpg (path, w, 1, 3, row, 90);
		if (!ok)
		{
			fprintf (stderr, "cannot write fixture %s\n", path);
			exit (2);
		}
	}

	w = IMG_MAX_DECODE_DIM;
	snprintf (name, sizeof(name), "wide%d", w);
	snprintf (what, sizeof(what), "cap: a %d-wide PNG loads", w);
	Check (IMG_LoadReplacement (name, NULL, true, &rep) && rep.width == w, what);
	IMG_FreeReplacement (&rep);
	snprintf (name, sizeof(name), "wide%d", w + 1);
	snprintf (what, sizeof(what), "cap: a %d-wide PNG is refused", w + 1);
	Check (!IMG_LoadReplacement (name, NULL, true, &rep), what);
	snprintf (name, sizeof(name), "widej%d", w);
	snprintf (what, sizeof(what), "cap: a %d-wide JPEG loads", w);
	Check (IMG_LoadReplacement (name, NULL, true, &rep) && rep.width == w, what);
	IMG_FreeReplacement (&rep);
	snprintf (name, sizeof(name), "widej%d", w + 1);
	snprintf (what, sizeof(what), "cap: a %d-wide JPEG is refused", w + 1);
	Check (!IMG_LoadReplacement (name, NULL, true, &rep), what);
}

static unsigned long Crc32 (const byte *p, size_t n)
{
	unsigned long	c = 0xffffffffUL;
	size_t		i;
	int		k;

	for (i = 0; i < n; i++)
	{
		c ^= p[i];
		for (k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xedb88320UL & (0UL - (c & 1)));
	}
	return c ^ 0xffffffffUL;
}

static void Put32 (byte *p, unsigned long v)
{
	p[0] = (byte)(v >> 24); p[1] = (byte)(v >> 16); p[2] = (byte)(v >> 8); p[3] = (byte) v;
}

/* Write a 2x1 PNG of comp channels (1 grey, 3 RGB) whose first pixel is the
 * tRNS colour key, as textures/<name>.png.  key is the chunk body. */
static void WriteKeyedPng (const char *name, const byte *px, int comp,
			   const byte *key, int keylen)
{
	byte		*png, chunk[12 + 6];
	int		len;
	char		path[1024];
	FILE		*f;

	png = stbi_write_png_to_mem (px, 2 * comp, 2, 1, comp, &len);
	if (!png || len < 33)
	{
		fprintf (stderr, "cannot encode %s\n", name);
		exit (2);
	}

	Put32 (chunk, (unsigned long) keylen);
	memcpy (chunk + 4, "tRNS", 4);
	memcpy (chunk + 8, key, (size_t) keylen);
	Put32 (chunk + 8 + keylen, Crc32 (chunk + 4, 4 + (size_t) keylen));

	MkdirP ("textures");
	snprintf (path, sizeof(path), "%s/textures/%s.png", root, name);
	f = fopen (path, "wb");
	/* signature (8) + IHDR (4 + 4 + 13 + 4) = 33: tRNS goes right after */
	if (!f || fwrite (png, 1, 33, f) != 33 ||
	    fwrite (chunk, 1, (size_t)(12 + keylen), f) != (size_t)(12 + keylen) ||
	    fwrite (png + 33, 1, (size_t)(len - 33), f) != (size_t)(len - 33))
	{
		fprintf (stderr, "cannot write fixture %s\n", path);
		exit (2);
	}
	fclose (f);
	STBIW_FREE (png);
}

/* An RGB or grey PNG whose transparency is a tRNS colour key: the keyed
 * texel comes back with alpha 0, so the image must count as having alpha
 * or it uploads without TEX_ALPHA.  stb 2.30 reports such a file as 4 (or
 * 2) channels; this pins that, so a different stb cannot quietly drop it. */
static void Case_PngTrns (void)
{
	static const byte	rgb[2 * 3] = { 10, 20, 30, 200, 0, 0 };
	static const byte	rgbkey[6] = { 0, 10, 0, 20, 0, 30 };
	static const byte	grey[2] = { 40, 220 };
	static const byte	greykey[2] = { 0, 40 };
	imgreplace_t		rep;
	int			len;
	byte			*png;
	char			path[1024];
	FILE			*f;

	WriteKeyedPng ("keyedrgb", rgb, 3, rgbkey, 6);
	WriteKeyedPng ("keyedgrey", grey, 1, greykey, 2);

	Check (IMG_LoadReplacement ("keyedrgb", NULL, true, &rep) && rep.rgba &&
	       rep.has_alpha && rep.rgba[3] == 0 && rep.rgba[7] == 255,
	       "trns: an RGB PNG with a tRNS key has alpha, the key texel transparent");
	IMG_FreeReplacement (&rep);
	Check (IMG_LoadReplacement ("keyedgrey", NULL, true, &rep) && rep.rgba &&
	       rep.has_alpha && rep.rgba[3] == 0 && rep.rgba[7] == 255,
	       "trns: a grey PNG with a tRNS key has alpha, the key texel transparent");
	IMG_FreeReplacement (&rep);

	/* the same RGB image without the chunk stays opaque */
	png = stbi_write_png_to_mem (rgb, 2 * 3, 2, 1, 3, &len);
	snprintf (path, sizeof(path), "%s/textures/unkeyed.png", root);
	f = fopen (path, "wb");
	if (!png || !f || fwrite (png, 1, (size_t) len, f) != (size_t) len)
	{
		fprintf (stderr, "cannot write fixture %s\n", path);
		exit (2);
	}
	fclose (f);
	STBIW_FREE (png);
	Check (IMG_LoadReplacement ("unkeyed", NULL, true, &rep) && !rep.has_alpha,
	       "trns: an RGB PNG without tRNS has no alpha");
	IMG_FreeReplacement (&rep);
}

/* The r_fastsky fill R_InitSkyReplacement takes from a replaced front layer. */
static void Case_AverageColor (void)
{
	byte		px[4 * 4];
	imgreplace_t	r;
	float		rgb[3] = { -1.0f, -1.0f, -1.0f };

	memset (&r, 0, sizeof(r));
	r.width = 4;
	r.height = 1;
	r.rgba = px;
	/* two visible texels, red and blue; two holes full of white that must
	 * not count */
	px[0] = 255; px[1] = 0;   px[2] = 0;   px[3] = 255;
	px[4] = 0;   px[5] = 0;   px[6] = 255; px[7] = 1;
	px[8] = 255; px[9] = 255; px[10] = 255; px[11] = 0;
	px[12] = 255; px[13] = 255; px[14] = 255; px[15] = 0;
	Check (IMG_AverageOpaqueColor (&r, rgb), "flat: visible texels give a colour");
	Check (rgb[0] > 0.49f && rgb[0] < 0.51f && rgb[1] == 0.0f && rgb[2] > 0.49f && rgb[2] < 0.51f,
	       "flat: mean of the visible texels only");

	px[3] = px[7] = 0;
	rgb[0] = -1.0f;
	Check (!IMG_AverageOpaqueColor (&r, rgb) && rgb[0] == -1.0f,
	       "flat: a fully transparent layer leaves the colour alone");

	r.rgba = NULL;
	Check (!IMG_AverageOpaqueColor (&r, rgb), "flat: no texels, no colour");
}

static int RemoveEntry (const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void) st; (void) flag; (void) ftw;
	return remove (path);
}

int main (void)
{
	const char	*tmpdir = getenv ("TMPDIR");
	char		tmpl[512];

	snprintf (tmpl, sizeof(tmpl), "%s/imgcheck.XXXXXX",
		  (tmpdir && *tmpdir) ? tmpdir : "/tmp");
	if (!mkdtemp (tmpl))
	{
		perror ("mkdtemp");
		return 2;
	}
	q_strlcpy (root, tmpl, sizeof(root));
	r_external_textures.integer = 1;

	Case_WorldProbeOrder ();
	Case_LiquidName ();
	Case_JpgDecodes ();
	Case_JpgRanksBelowPngAndTga ();
	Case_TgaTypes ();
	Case_TgaEdges ();
	Case_SpriteFrame ();
	Case_Sky ();
	Case_LongReplacementNames ();
	Case_2D ();
	Case_Tga16 ();
	Case_DimensionCap ();
	Case_PngTrns ();
	Case_AverageColor ();
	Case_TextEff ();
	Case_Disabled ();

	if (nftw (root, RemoveEntry, 16, FTW_DEPTH | FTW_PHYS) != 0)
		fprintf (stderr, "warning: could not remove %s\n", root);

	if (failures)
	{
		fprintf (stderr, "imgcheck: %d failure(s)\n", failures);
		return 1;
	}
	printf ("imgcheck: all cases passed\n");
	return 0;
}
