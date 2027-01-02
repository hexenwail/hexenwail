/* Standalone check of img_load.c's replacement search: which files are
 * probed, in what order, and which one wins.  Issue #785 added the jsHexen2
 * texture-pack layouts -- .jpg images, sprite frames as models/<spr>_<n>,
 * and the classic sky as <sky>_solid / <sky>_alpha -- on top of the existing
 * per-map-then-shared world texture search.
 *
 * The filesystem is a stub rooted at a scratch directory this program fills
 * itself, so every probe is recorded and the test can assert the exact
 * sequence. Images are generated at run time: no binary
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

/* Every question the search asks of the filesystem, so a case can hold the
 * cost of a search to a number (#1225). */
static int	fileexists_calls, direxists_calls, open_calls;

/* Model the path_id contract, not a loader-specific preference: a loose
 * file and a mounted member in one gamedir have the same id. */
static unsigned int topdir = 1;

unsigned int FS_GetGamedirPathID (void)
{
	return topdir;
}

static unsigned int Lookup (const char *name, char full[1024], int directory)
{
	struct stat st;
	unsigned int id;

	for (id = topdir; id; id >>= 1)
	{
		const char *sub = id == 4 ? "mod/" : id == 2 ? "portals/" : "";
		snprintf (full, 1024, "%s/%s%s", root, sub, name);
		if (!stat (full, &st) && (directory ? S_ISDIR (st.st_mode) : S_ISREG (st.st_mode)))
			return id;
	}
	return 0;
}

qboolean FS_FileExists (const char *filename, unsigned int *path_id)
{
	char full[1024];
	unsigned int id = Lookup (filename, full, 0);

	fileexists_calls++;
	if (path_id)
		*path_id = id;
	return id != 0;
}

qboolean FS_DirectoryExists (const char *dirname)
{
	char full[1024];
	direxists_calls++;
	return Lookup (dirname, full, 1) != 0;
}

long FS_OpenFileHandle_Silent (const char *filename, fshandle_t *fh, unsigned int *path_id)
{
	char	full[1024];
	FILE	*f;
	long	n;

	unsigned int id;

	Probe (filename);
	open_calls++;
	id = Lookup (filename, full, 0);
	if (!id)
		return -1;
	if (path_id)
		*path_id = id;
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

qboolean	gl_have_s3tc, gl_have_rgtc, gl_have_bptc, gl_have_astc;
cvar_t		developer;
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

/* #1225: what one model skin's full material search costs, the shape of a
 * map load.  A mod over the base (so every hit is stat'ed for its gamedir
 * first) and no texture pack at all: the skin's own models/ is the only
 * candidate directory any searchpath has.  Before the fix every candidate was
 * probed in every format whether its directory existed or not -- the legacy
 * textures/models/ root (#917) doubled the cost of every skin and sidecar
 * (#1026's _orm the latest), and that is what this pins.  The answer must not
 * move: the base PNG still wins.  Runs in a fresh root, so no other case's
 * directories exist. */
static void Case_LookupCount (void)
{
	char		saved[512];
	imgreplace_t	rep;
	qboolean	orm;
	int		found, lookups;

	q_strlcpy (saved, root, sizeof(saved));
	q_strlcat (root, "/count", sizeof(root));
	mkdir (root, 0755);
	topdir = 4;
	WriteImage ("models/axe_0.png", 90, 0, 0, 255);
	fileexists_calls = direxists_calls = open_calls = 0;

	/* As Mod_LoadMaterialMaps does it, inside the model's batch. */
	FS_LookupBatchBegin ();
	found = IMG_LoadReplacement ("models/axe_0", NULL, true, &rep) &&
		rep.rgba && rep.rgba[0] == 90;
	IMG_FreeReplacement (&rep);
	found += !IMG_LoadReplacementNormal ("models/axe_0", NULL, &rep);
	found += !IMG_LoadReplacementSpecular ("models/axe_0", NULL, &rep, &orm);
	FS_LookupBatchEnd ();

	lookups = fileexists_calls + direxists_calls + open_calls;
	Check (found == 3, "count: the base skin wins and no sidecar appears");
	/* 5 searches (skin, _norm, _bump, _orm, _gloss) x 6 formats in models/,
	 * 5 for the decoded-only _bump: 29 existence checks, the two candidate
	 * directories asked once each for the whole batch, and the winning PNG
	 * opened, 32 in all.  Before #1225: 58 existence checks and the open. */
	if (lookups > 32 || direxists_calls != 2)
		fprintf (stderr, "  count: %d file, %d directory, %d open\n",
			 fileexists_calls, direxists_calls, open_calls);
	Check (lookups <= 32, "count: one skin's material search stays within 32 lookups");
	Check (direxists_calls == 2, "count: each candidate directory asked once per batch");

	/* A directory answer lasts one generation.  A searchpath change mid-batch
	 * (a gamedir switch under the connect plaque) invalidates it, and only
	 * that makes the new gamedir's directory visible. */
	topdir = 1;
	WriteImage ("mod/skins9/foo.png", 70, 0, 0, 255);
	FS_LookupBatchBegin ();
	Check (!IMG_LoadReplacement ("skins9/foo", NULL, true, &rep),
	       "count: no skins9/ before the mod is mounted");
	topdir = 4;
	Check (!IMG_LoadReplacement ("skins9/foo", NULL, true, &rep),
	       "count: a mount without Invalidate is not seen in the batch");
	FS_LookupBatchInvalidate ();
	found = IMG_LoadReplacement ("skins9/foo", NULL, true, &rep) && rep.rgba && rep.rgba[0] == 70;
	Check (found, "count: after Invalidate the new gamedir's directory is searched");
	if (found)
		IMG_FreeReplacement (&rep);
	FS_LookupBatchEnd ();

	topdir = 1;
	q_strlcpy (root, saved, sizeof(root));
}

static void Case_WorldProbeOrder (void)
{
	static const char *expect[] = {
		"textures/demo1/rtex008.dds", "textures/demo1/rtex008.ktx",
		"textures/demo1/rtex008.png", "textures/demo1/rtex008.tga",
		"textures/demo1/rtex008.jpg", "textures/demo1/rtex008.pcx",
		"textures/demo1/textures/rtex008.dds", "textures/demo1/textures/rtex008.ktx",
		"textures/demo1/textures/rtex008.png", "textures/demo1/textures/rtex008.tga",
		"textures/demo1/textures/rtex008.jpg", "textures/demo1/textures/rtex008.pcx",
		"textures/rtex008.dds", "textures/rtex008.ktx",
		"textures/rtex008.png", "textures/rtex008.tga",
		"textures/rtex008.jpg", "textures/rtex008.pcx",
		"rtex008.dds", "rtex008.ktx", "rtex008.png", "rtex008.tga",
		"rtex008.jpg", "rtex008.pcx",
	};
	imgreplace_t	rep;
	int		i, ok = 1;

	/* The search skips a directory no searchpath has (#1225), so the order
	 * is pinned over directories that exist and hold nothing. */
	MkdirP ("textures/demo1/textures");
	ResetProbes ();
	Check (!IMG_LoadReplacement ("rtex008", "maps/demo1.bsp", true, &rep),
	       "world: nothing on disk, nothing found");
	ok = (numprobes == (int)(sizeof(expect) / sizeof(expect[0])));
	for (i = 0; ok && i < numprobes; i++)
		ok = ProbeIs (i, expect[i]);
	if (!ok)
		DumpProbes ();
	Check (ok, "world: map, nested map, shared, root; dds ktx png tga jpg pcx in each");
}

static void Case_LiquidName (void)
{
	imgreplace_t	rep;

	ResetProbes ();
	IMG_LoadReplacement ("*rtex346", NULL, false, &rep);
	Check (ProbeIs (0, "textures/#rtex346.dds"), "liquid: '*' is written '#'");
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

static void Case_LegacyPaths (void)
{
	const char *map = "maps/legacy.bsp";
	imgreplace_t rep;
	qboolean a;
	int w, h;
	byte *data;

	WriteImage ("#stream.png", 10, 0, 0, 255);
	WriteImage ("textures/#stream.png", 20, 0, 0, 255);
	WriteImage ("textures/legacy/textures/#stream.tga", 30, 0, 0, 255);
	WriteImage ("textures/legacy/textures/models/spark_1.png", 40, 0, 0, 128);
	WriteImage ("textures/legacy/TextEff/grain.tga", 50, 0, 0, 255);
	WriteImage ("textures/TextEff/grain.png", 60, 0, 0, 255);
	WriteImage ("textures/models/axe_0.png", 70, 0, 0, 255);
	WriteImage ("textures/legacy/models/axe_0.png", 80, 0, 0, 255);
	WriteImage ("models/axe_0.tga", 90, 0, 0, 255);
	IMG_SetTextureMap (map);
	Check (IMG_LoadReplacement ("*stream", map, true, &rep) && rep.rgba && rep.rgba[0] == 30,
	       "legacy: nested map TGA beats shared PNG");
	IMG_FreeReplacement (&rep);
	WriteImage ("textures/legacy/#stream.tga", 100, 0, 0, 255);
	WriteImage ("textures/legacy/#stream.png", 110, 0, 0, 255);
	Check (IMG_LoadReplacement ("*stream", map, true, &rep) && rep.rgba && rep.rgba[0] == 110,
	       "legacy: direct map first, PNG before TGA");
	IMG_FreeReplacement (&rep);
	Check (IMG_LoadSpriteFrameReplacement ("models/spark.spr", 1, &rep) &&
	       rep.rgba && rep.rgba[0] == 40 && rep.rgba[3] == 128,
	       "legacy: nested map sprite retains alpha");
	IMG_FreeReplacement (&rep);
	Check (IMG_LoadReplacement ("models/axe_0", NULL, true, &rep) && rep.rgba && rep.rgba[0] == 90,
	       "legacy: direct model wins over nested and shared alternatives");
	IMG_FreeReplacement (&rep);
	data = IMG_LoadExternalTexture ("TextEff/grain", &w, &h, &a);
	Check (data && data[0] == 50, "legacy: per-map effect beats textures/TextEff");
	free (data);
	WriteImage ("TextEff/grain.tga", 120, 0, 0, 255);
	data = IMG_LoadExternalTexture ("TextEff/grain", &w, &h, &a);
	Check (data && data[0] == 120, "legacy: direct TextEff wins");
	free (data);
	/* A later streaming lookup must not see a different pack halfway
	 * through a map, but reloading the same map must pick up the change. */
	r_external_textures.integer = 0;
	Check (IMG_LoadReplacement ("*stream", map, true, &rep) && rep.rgba && rep.rgba[0] == 110,
	       "legacy: pending HD toggle keeps streamed textures consistent");
	IMG_FreeReplacement (&rep);
	IMG_SetTextureMap (map);
	Check (!IMG_LoadReplacement ("*stream", map, true, &rep),
	       "legacy: reloading textures applies HD toggle");
	r_external_textures.integer = 1;
	IMG_SetTextureMap ("maps/another.bsp");
	Check (!IMG_LoadSpriteFrameReplacement ("models/spark.spr", 1, &rep),
	       "legacy: map-local sprite not carried over");
	IMG_SetTextureMap (NULL);
	WriteImage ("bare.tga", 130, 0, 0, 255);
	Check (IMG_LoadReplacement ("bare", map, true, &rep) && rep.rgba && rep.rgba[0] == 130,
	       "legacy: bare fallback");
	IMG_FreeReplacement (&rep);
	ResetProbes ();
	Check (!IMG_LoadReplacement ("../bare", map, true, &rep) && !numprobes,
	       "legacy: a BSP name cannot walk up from the gamedir");
}

static void Case_Layered (void)
{
	const char *map = "maps/layered.bsp";
	imgreplace_t rep;
	char path[1024];
	int w, h;
	qboolean a;
	byte *data;

	topdir = 4;
	WriteImage ("textures/layered/stone.png", 10, 0, 0, 255);
	WriteImage ("portals/textures/stone.png", 20, 0, 0, 255);
	WriteImage ("portals/textures/stone.tga", 30, 0, 0, 255);
	WriteImage ("mod/stone.tga", 40, 0, 0, 255);
	WriteImage ("models/shield_0.png", 50, 0, 0, 255);
	WriteImage ("mod/textures/layered/textures/models/shield_0.jpg", 60, 0, 0, 255);
	WriteImage ("TextEff/spark.png", 70, 0, 0, 255);
	WriteImage ("mod/textures/TextEff/spark.tga", 80, 0, 0, 255);
	IMG_SetTextureMap (map);
	ResetProbes ();
	Check (IMG_LoadReplacement ("stone", map, true, &rep) && rep.rgba && rep.rgba[0] == 40,
	       "layers: mod root TGA wins");
	/* RLE TGA reopens through stb. Neither open may be the base-map PNG. */
	for (int i = 0; i < numprobes; i++)
		Check (ProbeIs (i, "stone.tga"), "layers: do not decode shadowed base images");
	IMG_FreeReplacement (&rep);
	snprintf (path, sizeof(path), "%s/mod/stone.tga", root);
	Check (!truncate (path, 1), "layers: truncate fixture");
	Check (IMG_LoadReplacement ("stone", map, true, &rep) && rep.rgba && rep.rgba[0] == 20,
	       "layers: bad mod image falls back to mission pack, retaining PNG precedence");
	IMG_FreeReplacement (&rep);
	Check (IMG_LoadReplacement ("models/shield_0", NULL, true, &rep) && rep.rgba &&
	       Near (rep.rgba[0], 60), "layers: nested mod JPEG beats direct base model");
	IMG_FreeReplacement (&rep);
	data = IMG_LoadExternalTexture ("TextEff/spark", &w, &h, &a);
	Check (data && data[0] == 80, "layers: decoded-only callers respect mod priority too");
	free (data);
	IMG_SetTextureMap (NULL);
	topdir = 1;
}

static void LE32 (byte *p, unsigned int v)
{
	p[0] = (byte)v;
	p[1] = (byte)(v >> 8);
	p[2] = (byte)(v >> 16);
	p[3] = (byte)(v >> 24);
}

static void WriteContainer (const char *rel, const byte *data, size_t size)
{
	char path[1024];
	FILE *f;

	snprintf (path, sizeof(path), "%s/%s", root, rel);
	f = fopen (path, "wb");
	if (!f || fwrite (data, 1, size, f) != size || fclose (f))
	{
		fprintf (stderr, "cannot write fixture %s\n", path);
		exit (2);
	}
}

/* Default layout: 24-bit BGR or 32-bit BGRA. Zero pitch omits DDSD_PITCH. */
static void MakeDDS (byte *d, int w, int h, int bits, unsigned int pitch)
{
	memset (d, 0, 128);
	memcpy (d, "DDS ", 4);
	LE32 (d + 4, 124);
	LE32 (d + 8, 0x1007 | (pitch ? 8 : 0));
	LE32 (d + 12, h);
	LE32 (d + 16, w);
	LE32 (d + 20, pitch);
	LE32 (d + 76, 32);
	LE32 (d + 80, bits == 32 ? 0x41 : 0x40);
	LE32 (d + 88, bits);
	LE32 (d + 92, 0xff0000);
	LE32 (d + 96, 0xff00);
	LE32 (d + 100, 0xff);
	LE32 (d + 104, bits == 32 ? 0xff000000 : 0);
	LE32 (d + 108, 0x1000);
}

static void Case_RawDDS (void)
{
	static const byte padded[] = { 3,2,1, 6,5,4, 88,99, 9,8,7, 12,11,10, 99,88 };
	static const byte expected[] = { 1,2,3,255, 4,5,6,255, 7,8,9,255, 10,11,12,255 };
	byte d[128 + sizeof(padded)], *data;
	int w, h;
	qboolean a;
	imgreplace_t rep;

	MkdirP ("textures");
	MakeDDS (d, 2, 2, 24, 8);
	memcpy (d + 128, padded, sizeof(padded));
	WriteContainer ("textures/padded.dds", d, sizeof(d));
	Check (IMG_LoadReplacement ("padded", NULL, true, &rep) && rep.rgba && !rep.blocks &&
	       !rep.has_alpha && rep.width == 2 && rep.height == 2 &&
	       !memcmp (rep.rgba, expected, sizeof(expected)), "dds: BGR row padding and orientation");
	IMG_FreeReplacement (&rep);

	MakeDDS (d, 1, 2, 32, 0);
	/* ABGR in file order: alpha in the low byte, not the high one. */
	LE32 (d + 92, 0xff000000);
	LE32 (d + 96, 0xff0000);
	LE32 (d + 100, 0xff00);
	LE32 (d + 104, 0xff);
	LE32 (d + 128, 0x11223300);
	LE32 (d + 132, 0x44556680);
	WriteContainer ("textures/alpha.dds", d, 136);
	data = IMG_LoadExternalTexture ("alpha", &w, &h, &a);
	Check (data && a && w == 1 && h == 2 && !memcmp (data, "\x11\x22\x33\x00\x44\x55\x66\x80", 8),
	       "dds: decoded-only loader preserves swapped channels, transparent and partial alpha");
	free (data);

	MakeDDS (d, 1, 1, 32, 0);
	LE32 (d + 80, 0x40);
	LE32 (d + 104, 0);
	LE32 (d + 128, 0x00112233);
	WriteContainer ("textures/unused.dds", d, 132);
	Check (IMG_LoadReplacement ("unused", NULL, false, &rep) && !rep.has_alpha &&
	       rep.rgba && !memcmp (rep.rgba, "\x11\x22\x33\xff", 4), "dds: unused X is not alpha");
	IMG_FreeReplacement (&rep);

	MakeDDS (d, 1, 1, 32, 0);
	LE32 (d + 92, 0x3ff);
	LE32 (d + 96, 0xffc00);
	LE32 (d + 100, 0x3ff00000);
	LE32 (d + 104, 0xc0000000);
	LE32 (d + 128, 0x80000000 | (512 << 10) | 1023);
	WriteContainer ("textures/packed.dds", d, 132);
	Check (IMG_LoadReplacement ("packed", NULL, true, &rep) && rep.rgba && rep.has_alpha &&
	       !memcmp (rep.rgba, "\xff\x80\x00\xaa", 4), "dds: normalized 10:10:10:2 channels");
	IMG_FreeReplacement (&rep);
}

static void Case_DDSEdges (void)
{
	static const struct { int offset; unsigned int value; const char *what; } invalid[] = {
		{ 12, 0, "dds: zero height" }, { 16, 0xffffffff, "dds: oversized width" },
		{ 20, 5, "dds: short pitch" }, { 20, 0x80000000, "dds: pitch overflow" },
		{ 76, 0, "dds: pixel format size" }, { 88, 16, "dds: unsupported bit depth" },
		{ 92, 0, "dds: missing mask" }, { 92, 0xff00, "dds: overlapping masks" },
		{ 92, 0xff000000, "dds: mask exceeds pixel" }, { 92, 0x810000, "dds: split mask" },
		{ 112, 0x200, "dds: cube map" }, { 112, 0x200000, "dds: volume" }
	};
	static byte d[128 + (IMG_MAX_DECODE_DIM + 1) * 4];
	imgreplace_t rep;
	size_t i;
	int w;

	for (i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
	{
		MakeDDS (d, 2, 2, 24, 8);
		LE32 (d + invalid[i].offset, invalid[i].value);
		WriteContainer ("textures/invalid.dds", d, 144);
		Check (!IMG_LoadReplacement ("invalid", NULL, true, &rep) && !rep.rgba && !rep.blocks,
		       invalid[i].what);
		IMG_FreeReplacement (&rep);
	}
	MakeDDS (d, 2, 2, 32, 8);
	LE32 (d + 104, 0xff00);
	WriteContainer ("textures/invalid.dds", d, 144);
	Check (!IMG_LoadReplacement ("invalid", NULL, false, &rep), "dds: overlapping alpha mask");
	IMG_FreeReplacement (&rep);
	MakeDDS (d, 2, 2, 24, 8);
	WriteImage ("textures/invalid.png", 42, 43, 44, 255);
	for (i = 127; i < 144; i++)
	{
		WriteContainer ("textures/invalid.dds", d, i);
		Check (IMG_LoadReplacement ("invalid", NULL, true, &rep) && rep.rgba &&
		       rep.width == 4 && rep.rgba[0] == 42, "dds: truncated header, pixels or padding fall back");
		IMG_FreeReplacement (&rep);
	}
	for (w = IMG_MAX_DECODE_DIM; w <= IMG_MAX_DECODE_DIM + 1; w++)
	{
		MakeDDS (d, w, 1, 24, 0);
		WriteContainer ("textures/widedds.dds", d, 128 + 3 * w);
		if (w == IMG_MAX_DECODE_DIM)
			Check (IMG_LoadReplacement ("widedds", NULL, true, &rep) && rep.width == w,
			       "dds: dimension cap inclusive");
		else
			Check (!IMG_LoadReplacement ("widedds", NULL, true, &rep), "dds: dimension cap + 1");
		IMG_FreeReplacement (&rep);
	}
}

static void Case_DDSOrder (void)
{
	byte d[156] = { 0 };
	byte ktx[76] = { 0xab, 'K', 'T', 'X', ' ', '1', '1', 0xbb, 13, 10, 26, 10 };
	imgreplace_t rep;
	qboolean orm;

	LE32 (ktx + 12, 0x04030201);
	LE32 (ktx + 20, 1);
	LE32 (ktx + 28, GL_COMPRESSED_RGB_S3TC_DXT1_EXT);
	LE32 (ktx + 32, GL_RGB);
	LE32 (ktx + 36, 4);
	LE32 (ktx + 40, 4);
	LE32 (ktx + 52, 1);
	LE32 (ktx + 56, 1);
	LE32 (ktx + 64, 8);
	ktx[68] = 17;
	WriteContainer ("textures/rank.ktx", ktx, sizeof(ktx));
	WriteImage ("textures/rank.png", 62, 1, 2, 255);
	MakeDDS (d, 1, 1, 24, 0);
	d[130] = 51;
	WriteContainer ("textures/rank.dds", d, 131);
	gl_have_s3tc = true;
	Check (IMG_LoadReplacement ("rank", NULL, true, &rep) && rep.blocks && !rep.rgba &&
	       rep.blocks[0] == 17, "dds: supported KTX beats raw DDS");
	IMG_FreeReplacement (&rep);
	Check (IMG_LoadReplacement ("rank", NULL, false, &rep) && rep.rgba && rep.rgba[0] == 51,
	       "dds: raw before PNG in decoded-only lookup");
	IMG_FreeReplacement (&rep);
	gl_have_s3tc = false;
	Check (IMG_LoadReplacement ("rank", NULL, true, &rep) && rep.rgba && rep.rgba[0] == 51,
	       "dds: unsupported KTX falls through to raw DDS");
	IMG_FreeReplacement (&rep);
	gl_have_s3tc = true;
	gl_max_size = 2;
	Check (IMG_LoadReplacement ("rank", NULL, true, &rep) && rep.rgba && rep.rgba[0] == 51,
	       "dds: KTX with no fitting mip falls through to raw DDS");
	IMG_FreeReplacement (&rep);
	gl_max_size = 4096;

	topdir = 4;
	MkdirP ("mod/textures");
	d[130] = 73;
	WriteContainer ("mod/textures/rank.dds", d, 131);
	Check (IMG_LoadReplacement ("rank", NULL, true, &rep) && rep.rgba && rep.rgba[0] == 73,
	       "dds: base KTX cannot preempt a mod's raw DDS");
	IMG_FreeReplacement (&rep);
	topdir = 1;
	MakeDDS (d, 4, 4, 0, 0);
	LE32 (d + 80, 4);
	memcpy (d + 84, "DXT1", 4);
	d[128] = 29;
	WriteContainer ("textures/rank.dds", d, 136);
	Check (IMG_LoadReplacement ("rank", NULL, true, &rep) && rep.blocks && rep.blocks[0] == 29,
	       "dds: compressed DDS still beats KTX");
	IMG_FreeReplacement (&rep);
	WriteContainer ("textures/armor_orm.dds", d, 136);
	Check (IMG_LoadReplacementSpecular ("armor", NULL, &rep, &orm) && orm &&
	       rep.blocks && rep.blocks[0] == 29, "orm: compressed DDS remains compressed");
	IMG_FreeReplacement (&rep);
	Check (IMG_LoadReplacement ("rank", NULL, false, &rep) && rep.rgba && rep.rgba[0] == 62,
	       "dds: decoded-only caller skips both compressed formats");
	IMG_FreeReplacement (&rep);
	memcpy (d + 84, "DX10", 4);
	LE32 (d + 128, 71);
	LE32 (d + 132, 3);
	LE32 (d + 140, 1);
	d[148] = 97;
	WriteContainer ("textures/rank.dds", d, sizeof(d));
	Check (IMG_LoadReplacement ("rank", NULL, true, &rep) && rep.blocks && rep.blocks[0] == 97,
	       "dds: compressed DX10 payload starts after the extension");
	IMG_FreeReplacement (&rep);
	WriteContainer ("textures/rank.dds", d, sizeof(d) - 1);
	Check (IMG_LoadReplacement ("rank", NULL, true, &rep) && rep.blocks && rep.blocks[0] == 17,
	       "dds: truncated DX10 falls through to KTX");
	IMG_FreeReplacement (&rep);
	gl_have_s3tc = false;
}

/* ASTC KTX 1.1 container loading: variable block dimensions (8x8 multi-mip,
 * 5x4 sRGB non-square), gl_have_astc gating, and exact mip-size validation. */
static void Case_KTX_ASTC (void)
{
	/* 20x13 ASTC 8x8 with 5 mip levels:
	 *   20x13 -> 3x2 = 6 blocks = 96 B
	 *   10x6  -> 2x1 = 2 blocks = 32 B
	 *    5x3  -> 1x1 = 1 block  = 16 B
	 *    2x1  -> 1x1 = 1 block  = 16 B
	 *    1x1  -> 1x1 = 1 block  = 16 B
	 * Total payload: 176 B, plus 5 x 4-byte imageSize prefixes = 196 B. */
	static const size_t mipsz[5] = { 96, 32, 16, 16, 16 };
	byte ktx8[64 + 196] = { 0xab, 'K', 'T', 'X', ' ', '1', '1', 0xbb, 13, 10, 26, 10 };
	/* 13x9 ASTC 5x4 sRGB, 1 level: ceil(13/5)*ceil(9/4) = 3*3 = 9 blocks = 144 B. */
	byte ktx5[64 + 4 + 144] = { 0xab, 'K', 'T', 'X', ' ', '1', '1', 0xbb, 13, 10, 26, 10 };
	/* Same 13x9 header with 4x4-sized imageSize (192 B): must be rejected. */
	byte ktxbad[64 + 4 + 192] = { 0xab, 'K', 'T', 'X', ' ', '1', '1', 0xbb, 13, 10, 26, 10 };
	imgreplace_t rep;
	size_t ofs;
	int i;

	LE32 (ktx8 + 12, 0x04030201);
	LE32 (ktx8 + 20, 1);
	LE32 (ktx8 + 28, GL_COMPRESSED_RGBA_ASTC_8x8_KHR);
	LE32 (ktx8 + 32, GL_RGBA);
	LE32 (ktx8 + 36, 20);
	LE32 (ktx8 + 40, 13);
	LE32 (ktx8 + 52, 1);
	LE32 (ktx8 + 56, 5);
	ofs = 64;
	for (i = 0; i < 5; i++)
	{
		LE32 (ktx8 + ofs, (unsigned int)mipsz[i]);
		ofs += 4;
		ktx8[ofs] = (byte)(0x40 + i);
		ofs += mipsz[i];
	}
	WriteContainer ("textures/astc8.ktx", ktx8, sizeof(ktx8));
	WriteImage ("textures/astc8.png", 88, 1, 2, 255);

	gl_have_astc = false;
	Check (IMG_LoadReplacement ("astc8", NULL, true, &rep) && rep.rgba && rep.rgba[0] == 88,
	       "astc: falls through to PNG when gl_have_astc is false");
	IMG_FreeReplacement (&rep);

	gl_have_astc = true;
	Check (IMG_LoadReplacement ("astc8", NULL, true, &rep) && rep.blocks && !rep.rgba &&
	       rep.glformat == GL_COMPRESSED_RGBA_ASTC_8x8_KHR && rep.has_alpha &&
	       rep.width == 20 && rep.height == 13 && rep.nummips == 5 &&
	       rep.mipsize[0] == 96 && rep.mipsize[1] == 32 && rep.mipsize[4] == 16 &&
	       rep.blocks[rep.mipofs[0]] == 0x40 && rep.blocks[rep.mipofs[1]] == 0x41 &&
	       rep.blocks[rep.mipofs[4]] == 0x44,
	       "astc: 8x8 multi-mip KTX loads with exact variable-block sizes");
	IMG_FreeReplacement (&rep);

	LE32 (ktx5 + 12, 0x04030201);
	LE32 (ktx5 + 20, 1);
	LE32 (ktx5 + 28, GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x4_KHR);
	LE32 (ktx5 + 32, GL_RGBA);
	LE32 (ktx5 + 36, 13);
	LE32 (ktx5 + 40, 9);
	LE32 (ktx5 + 52, 1);
	LE32 (ktx5 + 56, 1);
	LE32 (ktx5 + 64, 144);
	ktx5[68] = 0x73;
	WriteContainer ("textures/astc5.ktx", ktx5, sizeof(ktx5));
	Check (IMG_LoadReplacement ("astc5", NULL, true, &rep) && rep.blocks &&
	       rep.glformat == GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x4_KHR && rep.has_alpha &&
	       rep.nummips == 1 && rep.mipsize[0] == 144 && rep.blocks[0] == 0x73,
	       "astc: 5x4 sRGB KTX loads with 3x3 blocks (144 B)");
	IMG_FreeReplacement (&rep);

	memcpy (ktxbad, ktx5, 64);
	LE32 (ktxbad + 64, 192);
	WriteContainer ("textures/astcbad.ktx", ktxbad, sizeof(ktxbad));
	Check (!IMG_LoadReplacement ("astcbad", NULL, true, &rep),
	       "astc: rejects 5x4 KTX whose imageSize was computed for 4x4 blocks");

	gl_have_astc = false;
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

static void Case_Specular (void)
{
	imgreplace_t	rep;
	qboolean	orm = true;

	WriteImage ("textures/demo1/metal_gloss.png", 42, 0, 0, 255);
	Check (IMG_LoadReplacementSpecular ("metal", "maps/demo1.bsp", &rep, &orm) &&
	       !orm && rep.rgba && rep.rgba[0] == 42, "specular: per-map gloss fallback");
	IMG_FreeReplacement (&rep);

	WriteImage ("textures/metal_orm.png", 201, 82, 137, 255);
	Check (IMG_LoadReplacementSpecular ("metal", "maps/demo1.bsp", &rep, &orm) &&
	       orm && rep.rgba && rep.rgba[0] == 201 && rep.rgba[1] == 82 && rep.rgba[2] == 137,
	       "specular: packed RGB wins over even a per-map gloss");
	IMG_FreeReplacement (&rep);

	Check (!IMG_LoadReplacementSpecular ("plain", NULL, &rep, &orm) &&
	       !orm && !rep.rgba && !rep.blocks, "specular: no sidecar clears packed mode");
}

/* A replacement suffix that cannot fit MAX_QPATH whole is not probed under
 * its truncated spelling. */
static void Case_LongReplacementNames (void)
{
	char		model[80], sky[64];
	imgreplace_t	rep, solid, alpha;
	qboolean	orm = true;
	char		path[MAX_QPATH + sizeof(".png")];

	memset (model, 'a', sizeof(model));
	memcpy (model, "models/", 7);
	strcpy (model + 62, ".spr");	/* base 62 + "_3" needs 65 with the NUL */
	ResetProbes ();
	Check (!IMG_LoadSpriteFrameReplacement (model, 3, &rep) && numprobes == 0,
	       "sprite: an overlong frame name probes nothing");

	model[60] = '\0';
	ResetProbes ();
	Check (!IMG_LoadReplacementSpecular (model, NULL, &rep, &orm) && !orm && numprobes == 0,
	       "specular: an overlong ORM name probes nothing");
	model[59] = '\0';
	q_snprintf (path, sizeof(path), "%s_glo.png", model);
	WriteImage (path, 30, 0, 0, 255);
	Check (!IMG_LoadReplacementSpecular (model, NULL, &rep, &orm),
	       "specular: never load a truncated gloss name");
	q_snprintf (path, sizeof(path), "%s_orm.png", model);
	WriteImage (path, 31, 0, 0, 255);
	Check (IMG_LoadReplacementSpecular (model, NULL, &rep, &orm) && orm &&
	       rep.rgba && rep.rgba[0] == 31, "specular: ORM can fit when gloss cannot");
	IMG_FreeReplacement (&rep);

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
		"models/bspark_3.dds",
		"models/bspark_3.png", "models/bspark_3.tga",
		"models/bspark_3.jpg", "models/bspark_3.pcx",
		"textures/models/bspark_3.dds",
		"textures/models/bspark_3.png", "textures/models/bspark_3.tga",
		"textures/models/bspark_3.jpg", "textures/models/bspark_3.pcx",
	};
	imgreplace_t	rep;
	int		i, ok;

	ResetProbes ();
	Check (!IMG_LoadSpriteFrameReplacement ("models/bspark.spr", 3, &rep),
	       "sprite: nothing on disk, nothing found");
	ok = (numprobes == (int)(sizeof(expect) / sizeof(expect[0])));
	for (i = 0; ok && i < numprobes; i++)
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
	MkdirP ("models/v1.0");
	ResetProbes ();
	IMG_LoadSpriteFrameReplacement ("models/v1.0/flame", 0, &rep);
	Check (ProbeIs (0, "models/v1.0/flame_0.dds"), "sprite: only the file's extension is dropped");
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

/* TextEff/ is direct first in any case, with textures/TextEff as fallback. */
static void Case_TextEff (void)
{
	static const char *expect[] = {
		"TextEff/caust07.dds",
		"TextEff/caust07.png", "TextEff/caust07.tga",
		"TextEff/caust07.jpg", "TextEff/caust07.pcx",
		"textures/TextEff/caust07.dds",
		"textures/TextEff/caust07.png", "textures/TextEff/caust07.tga",
		"textures/TextEff/caust07.jpg", "textures/TextEff/caust07.pcx",
	};
	int		w, h, i, ok;
	qboolean	a;
	byte		*data;

	WriteImage ("TextEff/caust00.tga", 10, 200, 30, 255);
	ResetProbes ();
	data = IMG_LoadExternalTexture ("TextEff/caust00", &w, &h, &a);
	Check (data && w == 4 && h == 4 && Near (data[1], 200),
	       "texteff: TextEff/caust00.tga is found as-is");
	Check (ProbeIs (0, "TextEff/caust00.dds") && ProbeIs (1, "TextEff/caust00.png") &&
	       ProbeIs (2, "TextEff/caust00.tga"), "texteff: probed in the gamedir root, raw dds, png then tga");
	free (data);

	ResetProbes ();
	Check (!IMG_LoadExternalTexture ("TextEff/caust07", &w, &h, &a), "texteff: absent frame");
	ok = (numprobes == (int)(sizeof(expect) / sizeof(expect[0])));
	for (i = 0; ok && i < numprobes; i++)
		ok = ProbeIs (i, expect[i]);
	if (!ok)
		DumpProbes ();
	Check (ok, "texteff: direct then shared, decoded formats only");

	MkdirP ("texteff");	/* the stub's directories are case-sensitive */
	ResetProbes ();
	IMG_LoadExternalTexture ("texteff/detail", &w, &h, &a);
	Check (ProbeIs (0, "texteff/detail.dds"), "texteff: the folder is matched in any case");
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

	Case_LookupCount ();
	Case_WorldProbeOrder ();
	Case_LiquidName ();
	Case_JpgDecodes ();
	Case_JpgRanksBelowPngAndTga ();
	Case_LegacyPaths ();
	Case_Layered ();
	Case_RawDDS ();
	Case_DDSEdges ();
	Case_DDSOrder ();
	Case_KTX_ASTC ();
	Case_TgaTypes ();
	Case_TgaEdges ();
	Case_Specular ();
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
